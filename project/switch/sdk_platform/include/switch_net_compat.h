// Forced into the SDK's network files on the Switch (WORK_LOG 166): they include the BSD socket
// headers only for Linux / macOS; libnx provides them.
#pragma once
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>
