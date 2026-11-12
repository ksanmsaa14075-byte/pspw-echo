// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Block the PSN patch check during a BGFT URL install.
//
// For CUSA37423 (a PatchGo title), while PSN resolves, ShellCore runs
// scePatchCheckerIntCheckPatch and BGFT downloads the retail PSN package instead
// of our content_url (proof: notes/re/shellcore_bgft_patch_check.md). Making DNS
// for *.playstation.* fail makes the check return "no patch", so BGFT keeps our
// URL and downloads + installs it at the same time.
//
// Guard points the live kernel DNS (sceNetSetDnsInfoToKernel, all processes, not
// persisted across reboot) at a local UDP:53 responder that answers 0.0.0.0 for
// *.playstation.* / *.sony* and forwards every other name to the real upstream,
// so our own files.lbxmb.fr download keeps resolving. Restores on destruction.

namespace dns_block {

struct Guard {
    Guard();  // save DNS, start responder, point kernel DNS at 127.0.0.1
    ~Guard(); // restore DNS, stop responder
    Guard(const Guard &) = delete;
    Guard &operator=(const Guard &) = delete;
    bool active = false; // true when the redirect is in place
};

} // namespace dns_block
