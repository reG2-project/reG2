// The system's HTTP(S) client through naett (3rdParty/naett): the update check's and the server list's.
#pragma once

// naettInit, with what the platform's client needs (Android: the app's Java VM); false when it can't run. Main thread.
bool port_HttpInit();
