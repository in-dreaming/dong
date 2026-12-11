// SPDX-License-Identifier: MIT
// Interactive Demo controller (button clicks, ScrollView, text input) using @dong/ui.

import {
  Document,
  UiEvent,
  registerApp,
} from "@dong/ui";

export function main(): i32 {
  registerApp((doc: Document): void => {
    let clicks: i32 = 0;

    const clickCount = doc.mustById("click-count");
    const status = doc.mustById("status");
    const nameInput = doc.mustById("name-input");
    const msgInput = doc.mustById("message-input");
    const preview = doc.mustById("input-preview");

    const updateCount = (): void => {
      clickCount.setText(`Clicks: ${clicks}`);
    };

    const updatePreview = (): void => {
      const nameVal: string = nameInput.getValue();
      const msgVal: string = msgInput.getValue();
      let txt: string = "Preview: ";
      if (nameVal.length > 0) {
        txt = txt + `Hello, ${nameVal}! `;
      }
      if (msgVal.length > 0) {
        txt = txt + `Message: ${msgVal}`;
      }
      if (nameVal.length === 0 && msgVal.length === 0) {
        txt = txt + "(type something above)";
      }
      preview.setText(txt);
    };

    doc.mustById("btn-primary").on("click", (_ev: UiEvent): void => {
      clicks = clicks + 1;
      updateCount();
      status.setText(`Primary clicked! Total: ${clicks}`);
    });

    doc.mustById("btn-secondary").on("click", (_ev: UiEvent): void => {
      clicks = clicks + 1;
      updateCount();
      status.setText(`Secondary clicked! Total: ${clicks}`);
    });

    doc.mustById("btn-reset").on("click", (_ev: UiEvent): void => {
      clicks = 0;
      updateCount();
      status.setText("Counter reset!");
    });

    nameInput.on("input", (_ev: UiEvent): void => {
      updatePreview();
      status.setText("Typing name...");
    });

    msgInput.on("input", (_ev: UiEvent): void => {
      updatePreview();
      status.setText("Typing message...");
    });
  });

  return 0;
}
