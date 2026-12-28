#ifndef WSC_SERVER_SRC_API_API_SERVER_H_
#define WSC_SERVER_SRC_API_API_SERVER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "absl/status/statusor.h"
#include "src/api/web_file.h"
#include "src/config/config_store.h"
#include "src/config/live_tree.h"

namespace httplib {
class Server;
}  // namespace httplib

namespace wsc_server {

class EventLog;

// The JSON API over HTTP (CONFIG.org, "HTTP API"): reads and merge patches
// of the cfg, state and info trees, their schemas, and the change stream.
// Serves the web app beside it, whose pages use the API as any other client
// does. Runs its own threads; the trees must outlive it.
class ApiServer {
 public:
  struct Options {
    uint16_t port = 4516;       // 0 = any free port
    std::string bind_address;   // empty = all interfaces
    int max_event_streams = 4;  // open change streams at once
    // Names that clients may use for this server besides addresses and the
    // names of local networks (CONFIG.org, "Web pages").
    std::vector<std::string> host_names = {};
    // Sent as X-WSC-Server-Id on every response; empty: not sent.
    std::string server_id;
    // Asks for a restart (POST /api/v1/restart) and returns the answer's
    // body; runs on an API thread and must not wait for the restart.
    // None: the endpoint answers not_found.
    std::function<config::Json()> restart;
    std::span<const WebFile> web_files = {};  // the web app; empty: none
  };
  struct Trees {
    config::ConfigStore& cfg;
    const config::LiveTree& state;
    const config::LiveTree& info;
  };

  static absl::StatusOr<std::unique_ptr<ApiServer>> Start(
      const Options& options, Trees trees);

  ApiServer(const ApiServer&) = delete;
  ApiServer& operator=(const ApiServer&) = delete;
  ~ApiServer();  // closes the connections and joins the threads

  [[nodiscard]] uint16_t port() const { return port_; }

 private:
  ApiServer(std::unique_ptr<httplib::Server> server,
            std::shared_ptr<EventLog> events, config::ConfigStore& cfg,
            int cfg_listener);

  std::unique_ptr<httplib::Server> server_;
  std::shared_ptr<EventLog> events_;
  config::ConfigStore& cfg_;  // outlives this server
  int cfg_listener_;          // feeds events_
  uint16_t port_ = 0;
  std::thread thread_;
  // Sends the changes of the state and info trees while a client follows
  // the change stream.
  std::jthread watcher_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_API_API_SERVER_H_
