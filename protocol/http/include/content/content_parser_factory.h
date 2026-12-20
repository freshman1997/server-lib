#ifndef __NET_HTTP_CONTENT_PARSER_FACTORY_H__
#define __NET_HTTP_CONTENT_PARSER_FACTORY_H__
#include <unordered_map>
#include <memory>


#include "content_type.h"

namespace yuan::net::http 
{
    class HttpPacket;
    class ContentParser;

    class ContentParserFactory : public std::enable_shared_from_this<ContentParserFactory>
    {
    public:
        static std::shared_ptr<ContentParserFactory> get_instance()
        {
            static auto instance = std::make_shared<ContentParserFactory>();
            return instance;
        }

        ContentParserFactory();
        ~ContentParserFactory();

        bool parse_content(HttpPacket *packet);
        bool can_parse(ContentType type);

    private:
        std::unordered_map<ContentType, std::shared_ptr<ContentParser>> parsers_;
    };
}

#endif
