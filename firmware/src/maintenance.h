#pragma once

class WebServer;

namespace maintenance {
void routes(WebServer& server);
void prepareInternetSharing();
bool isInternetSharing();
bool busy();
bool rebootReady();
void tick();
void reset();
}
