// SD card: mounted on demand, shared by the Reader, Notes and SD card over Wi-Fi.
//
// The card has no detect pin: presence is found by mounting it, and a card
// pulled out is noticed on the next check, when an access fails.
#pragma once

namespace os::storage {

// True when a card is mounted and answers. With `recheck`, a card that was
// missing is looked for again and a mounted one is tested with a read.
bool sdAvailable(bool recheck = false);

}  // namespace os::storage
