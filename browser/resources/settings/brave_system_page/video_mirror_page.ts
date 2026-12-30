// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import 'chrome://resources/cr_elements/cr_button/cr_button.js';
import 'chrome://resources/cr_elements/cr_input/cr_input.js';
import '../settings_page/settings_section.js';
import '../settings_shared.css.js';

import {sendWithPromise} from 'chrome://resources/js/cr.js';
import {PolymerElement} from 'chrome://resources/polymer/v3_0/polymer/polymer_bundled.min.js'

import {getTemplate} from './video_mirror_page.html.js'

/** What VideoMirrorHandler answers. */
interface Status {
  isFound: boolean
  isPaired: boolean
  computer: string
  headset: string
  problem: string
  /** In milliseconds since 1970. */
  checked: number
}

const SUMMARIES = {
  paired: 'Headset ready',
  found: 'Headset found, not paired',
  missing: 'No headset',
}

/** Pairs the headset for "Play in VR", and says why it is not found. */
export class SettingsVideoMirrorPageElement extends PolymerElement {
  static get is() {
    return 'settings-video-mirror-page'
  }

  static get template() {
    return getTemplate()
  }

  static get properties() {
    return {
      status_: Object,
      state_: String,
      summary_: String,
      code_: {type: String, value: ''},
      asksCode_: {type: Boolean, value: false},
      isBusy_: {type: Boolean, value: false},
    }
  }

  declare private status_: Status|undefined
  declare private state_: keyof typeof SUMMARIES
  declare private summary_: string
  declare private code_: string
  declare private asksCode_: boolean
  declare private isBusy_: boolean

  override ready() {
    super.ready()
    this.check_()
  }

  private async ask_(message: string, ...values: string[]) {
    this.isBusy_ = true
    const status = await sendWithPromise<Status>(message, ...values)
    this.isBusy_ = false
    this.status_ = status
    this.state_ = 'missing'
    if (status.isFound) {
      this.state_ = status.isPaired ? 'paired' : 'found'
    }
    const when = new Date(status.checked).toLocaleTimeString()
    this.summary_ = `${SUMMARIES[this.state_]} (${when})`
    if (this.state_ !== 'found') {
      this.asksCode_ = false
    }
    return status
  }

  private async check_() {
    this.summary_ = 'Checking…'
    await this.ask_('checkVideoMirrorDevice')
  }

  private async showCode_() {
    const status = await this.ask_('showVideoMirrorCode')
    this.code_ = ''
    this.asksCode_ = this.state_ === 'found' && !status.problem
  }

  private async pair_() {
    await this.ask_('pairVideoMirrorDevice', this.code_)
  }

  private onKey_(event: KeyboardEvent) {
    if (event.key === 'Enter' && !this.isBusy_) {
      this.pair_()
    }
  }

  private canPair_(state: string, asksCode: boolean) {
    return state === 'found' && !asksCode
  }
}

declare global {
  interface HTMLElementTagNameMap {
    'settings-video-mirror-page': SettingsVideoMirrorPageElement
  }
}

customElements.define(
  SettingsVideoMirrorPageElement.is, SettingsVideoMirrorPageElement)
