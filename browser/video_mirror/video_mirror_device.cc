// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/video_mirror/video_mirror_device.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <algorithm>
#include <utility>

#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/values.h"

namespace video_mirror {

namespace {

constexpr base::TimeDelta kLookEvery = base::Seconds(3);
// The service may look through the network before it answers.
constexpr base::TimeDelta kPatience = base::Seconds(15);
constexpr size_t kLongestAnswer = 64 * 1024;

VideoMirrorDevice::Status AskNow(const std::string& method,
                                 const std::string& path) {
  VideoMirrorDevice::Status status;
  status.checked = base::Time::Now();
  base::ScopedFD socket = ConnectToService(method, path, &status.problem);
  if (!socket.is_valid()) {
    return status;
  }
  const timeval patience = {.tv_sec = kPatience.InSeconds()};
  setsockopt(socket.get(), SOL_SOCKET, SO_RCVTIMEO, &patience,
             sizeof(patience));
  std::string answer;
  char buffer[4096];
  while (answer.size() < kLongestAnswer) {
    const ssize_t count =
        HANDLE_EINTR(recv(socket.get(), buffer, sizeof(buffer), 0));
    if (count <= 0) {
      break;
    }
    answer.append(buffer, static_cast<size_t>(count));
  }
  const size_t body = answer.find("\r\n\r\n");
  std::optional<base::DictValue> said;
  if (body != std::string::npos) {
    said = base::JSONReader::ReadDict(
        std::string_view(answer).substr(body + 4), base::JSON_PARSE_RFC);
  }
  if (!said) {
    status.problem = base::StrCat(
        {"The Video AR service at ", kServiceAddress, ":",
         base::NumberToString(kServicePort),
         " did not say anything about the headset. It may be an older one."});
    return status;
  }
  status.is_found = said->FindBool("isOpen").value_or(false);
  status.is_paired = said->FindBool("isPaired").value_or(false);
  if (const std::string* headset = said->FindString("headset")) {
    status.headset = *headset;
  }
  if (const std::string* problem = said->FindString("problem")) {
    status.problem = *problem;
  }
  return status;
}

std::string Describe(const VideoMirrorDevice::Status& status) {
  return base::StrCat({status.is_found ? "found at " : "not found, last at ",
                       status.headset.empty() ? "nowhere" : status.headset,
                       status.is_paired ? ", paired" : ", not paired",
                       status.problem.empty() ? "" : ": ", status.problem});
}

}  // namespace

bool SendAll(int socket, std::string_view text) {
  while (!text.empty()) {
    const ssize_t count =
        HANDLE_EINTR(send(socket, text.data(), text.size(), MSG_NOSIGNAL));
    if (count <= 0) {
      return false;
    }
    text.remove_prefix(static_cast<size_t>(count));
  }
  return true;
}

base::ScopedFD ConnectToService(std::string_view method,
                                std::string_view path,
                                std::string* problem) {
  base::ScopedFD socket(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
  sockaddr_in address = {};
  address.sin_family = AF_INET;
  address.sin_port = htons(kServicePort);
  inet_pton(AF_INET, kServiceAddress, &address.sin_addr);
  // The header can't be sent by a page: it would have to ask first.
  const std::string asked =
      base::StrCat({method, " ", path, " HTTP/1.1\r\nHost: ", kServiceAddress,
                    "\r\nX-Video-Mirror: 1\r\n\r\n"});
  if (!socket.is_valid() ||
      HANDLE_EINTR(connect(socket.get(), reinterpret_cast<sockaddr*>(&address),
                           sizeof(address))) != 0 ||
      !SendAll(socket.get(), asked)) {
    const int error = errno;
    *problem = base::StrCat(
        {"The Video AR service of this computer (video-ar-videos) does not "
         "answer at ",
         kServiceAddress, ":", base::NumberToString(kServicePort), ": ",
         logging::SystemErrorCodeToString(error)});
    return base::ScopedFD();
  }
  const int yes = 1;
  setsockopt(socket.get(), IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
  return socket;
}

// static
VideoMirrorDevice* VideoMirrorDevice::Get() {
  static base::NoDestructor<VideoMirrorDevice> device;
  return device.get();
}

VideoMirrorDevice::VideoMirrorDevice() {
  watchers_.set_removal_callback(base::BindRepeating(
      &VideoMirrorDevice::OnUnwatched, base::Unretained(this)));
}

VideoMirrorDevice::~VideoMirrorDevice() = default;

void VideoMirrorDevice::Refresh(StatusCallback callback) {
  Ask("GET", "/browser/device", std::move(callback));
}

void VideoMirrorDevice::Check(StatusCallback callback) {
  Ask("POST", "/browser/look", std::move(callback));
}

void VideoMirrorDevice::ShowCode(StatusCallback callback) {
  Ask("POST", "/browser/code", std::move(callback));
}

void VideoMirrorDevice::Pair(const std::string& code, StatusCallback callback) {
  std::string digits;
  std::ranges::copy_if(code, std::back_inserter(digits),
                       &base::IsAsciiDigit<char>);
  Ask("POST", "/browser/pair/" + digits, std::move(callback));
}

base::CallbackListSubscription VideoMirrorDevice::Watch(
    base::RepeatingClosure callback) {
  if (!timer_.IsRunning()) {
    timer_.Start(FROM_HERE, kLookEvery, this, &VideoMirrorDevice::Look);
    Look();
  }
  return watchers_.Add(std::move(callback));
}

void VideoMirrorDevice::Look() {
  if (is_looking_) {
    return;
  }
  is_looking_ = true;
  Refresh(
      base::BindOnce([](VideoMirrorDevice* self,
                        const Status&) { self->is_looking_ = false; },
                     base::Unretained(this)));
}

void VideoMirrorDevice::Ask(std::string method,
                            std::string path,
                            StatusCallback callback) {
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&AskNow, std::move(method), std::move(path)),
      base::BindOnce(&VideoMirrorDevice::OnAnswered, base::Unretained(this),
                     std::move(callback)));
}

void VideoMirrorDevice::OnAnswered(StatusCallback callback, Status status) {
  const std::string before = status_ ? Describe(*status_) : "not looked for";
  const bool has_changed = is_found() != status.is_found ||
                           is_paired() != status.is_paired;
  status_ = std::move(status);
  if (const std::string now = Describe(*status_); now != before) {
    LOG(WARNING) << "Play in VR: the headset was " << before << ", and is "
                 << now;
  }
  std::move(callback).Run(*status_);
  if (has_changed) {
    watchers_.Notify();
  }
}

void VideoMirrorDevice::OnUnwatched() {
  if (watchers_.empty()) {
    timer_.Stop();
  }
}

}  // namespace video_mirror
