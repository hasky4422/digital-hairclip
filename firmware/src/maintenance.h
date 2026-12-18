#pragma once

class WebServer;

namespace maintenance {
void routes(WebServer& server, void (*displayProgress)(int));
void handleClient(WebServer& server);
bool busy();
bool rebootReady();
void reset();
}
