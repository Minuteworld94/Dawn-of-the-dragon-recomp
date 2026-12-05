// <netinet/ip.h> for the Switch build (WORK_LOG 166): libnx's socket headers have no ip.h; the SDK's
// Xbox network emulation only needs the basic socket types (no online play is used).
#pragma once
#include <netinet/in.h>
