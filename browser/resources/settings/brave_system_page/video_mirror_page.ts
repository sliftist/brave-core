// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

import 'chrome://resources/cr_elements/cr_button/cr_button.js';
import 'chrome://resources/cr_elements/cr_input/cr_input.js';
import '../settings_page/settings_section.js';
import '../settings_shared.css.js';

import type {CrInputElement} from 'chrome://resources/cr_elements/cr_input/cr_input.js';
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
  paired: 'Headset paired',
  found: 'Headset found, not paired',
  missing: 'No headset',
}

/** Of the code that the headset shows. It is given on as soon as all are there. */
const CODE_DIGITS = 6

export interface SettingsVideoMirrorPageElement {
  $: {
    code: CrInputElement
  }
}

/** Says whether the headset for "Play in VR" is found, and why not. "Check now" looks for it, and one that is not paired shows its code then, which is typed beside the button. */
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
    // The headset shows nothing only because somebody looks at the settings.
    this.ask_('getVideoMirrorDevice')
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
  }

  private async askForCode_(message: string, ...values: string[]) {
    await this.ask_(message, ...values)
    this.code_ = ''
    this.asksCode_ = this.state_ === 'found'
    if (this.asksCode_) {
      requestAnimationFrame(() => this.$.code.focus())
    }
  }

  private check_() {
    this.summary_ = 'Checking…'
    return this.askForCode_('checkVideoMirrorDevice')
  }

  private onCodeInput_() {
    const code = this.$.code.value.replace(/\D/g, '')
    if (code.length >= CODE_DIGITS && !this.isBusy_) {
      this.askForCode_('pairVideoMirrorDevice', code.slice(0, CODE_DIGITS))
    }
  }
}

declare global {
  interface HTMLElementTagNameMap {
    'settings-video-mirror-page': SettingsVideoMirrorPageElement
  }
}

customElements.define(
  SettingsVideoMirrorPageElement.is, SettingsVideoMirrorPageElement)
