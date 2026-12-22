#include "src/platform/listen_socket.h"

#include <cstdint>

#ifndef _WIN32
#include <sys/socket.h>
#endif

namespace wsc_server {

#ifdef _WIN32
// Without options Windows does just that; SO_REUSEADDR would share the port.
void ListenAlone(std::intptr_t /*socket*/) {}
#else
void ListenAlone(std::intptr_t socket) {
  const int on = 1;
  // When it fails, bind() may too, and says so.
  setsockopt(static_cast<int>(socket), SOL_SOCKET, SO_REUSEADDR, &on,
             sizeof(on));
}
#endif

}  // namespace wsc_server
