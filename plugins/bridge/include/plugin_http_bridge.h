#ifndef __YUAN_SERVER_PLUGIN_HTTP_BRIDGE_H__
#define __YUAN_SERVER_PLUGIN_HTTP_BRIDGE_H__

namespace yuan::app
{
class PluginHostService;
}

namespace yuan::net::http
{
class HttpServer;
}

namespace yuan::server
{
bool install_plugin_http_bridge(yuan::app::PluginHostService &plugin_host,
                                yuan::net::http::HttpServer &http_server);

} // namespace yuan::server

#endif
