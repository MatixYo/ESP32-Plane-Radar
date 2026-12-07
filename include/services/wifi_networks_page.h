#pragma once

class WebServer;

namespace services::wifi_networks {

/** Portal menu entry linking to the page. */
extern const char kPageMenuHtml[];

/** Register the "Saved networks" page (/networks) on the portal's web server.
 *  on_changed runs after every edit made through the page. */
void registerPage(WebServer& server, void (*on_changed)());

}  // namespace services::wifi_networks
