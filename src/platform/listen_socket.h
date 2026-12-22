#ifndef WSC_SERVER_SRC_PLATFORM_LISTEN_SOCKET_H_
#define WSC_SERVER_SRC_PLATFORM_LISTEN_SOCKET_H_

#include <cstdint>

namespace wsc_server {

// Prepares a TCP socket (an OS handle), before its bind(), to listen on a
// port that nothing else listens on: bind() fails when the port is taken, but
// not because of connections that a closed listener left behind.
void ListenAlone(std::intptr_t socket);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_LISTEN_SOCKET_H_
