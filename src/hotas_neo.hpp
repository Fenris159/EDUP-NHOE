#pragma once

namespace edtrace {
bool HotasNeoStart();
bool HotasNeoReady();
bool HotasNeoWrite(float level);
bool HotasNeoStop();
bool HotasNeoTest(float gain, unsigned duration);
}
