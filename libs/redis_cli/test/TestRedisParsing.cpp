#include "yuan/redis/resp_codec.h"

#include <cassert>
#include <iostream>

int main()
{
    using namespace yuan::redis;

    const std::string_view command_parts[] = {"SET", "key", "value"};
    const auto encoded = RespEncoder::encode(command_parts);
    assert(std::string(encoded.readable_span().begin(), encoded.readable_span().end()) ==
           "*3\r\n$3\r\nSET\r\n$3\r\nkey\r\n$5\r\nvalue\r\n");

    RespDecoder decoder;
    decoder.append(std::string_view("*2\r\n$5\r\nhello\r\n"));
    auto partial = decoder.next();
    assert(partial.status == RespDecodeStatus::need_more);
    decoder.append(std::string_view("$-1\r\n"));
    auto array = decoder.next();
    assert(array.status == RespDecodeStatus::complete);
    assert(array.value.is_array());
    assert(array.value.as_array()->size() == 2);
    assert((*array.value.as_array())[0].as_string() == "hello");
    assert((*array.value.as_array())[1].is_null());

    decoder.append(std::string_view("-ERR wrong type\r\n"));
    auto error = decoder.next();
    assert(error.status == RespDecodeStatus::complete);
    assert(error.value.is_error());
    assert(error.value.as_error()->message == "ERR wrong type");

    decoder.append(std::string_view("%2\r\n$1\r\na\r\n:1\r\n$1\r\nb\r\n#t\r\n"));
    auto map = decoder.next();
    assert(map.status == RespDecodeStatus::complete);
    assert(map.value.is_map());
    assert(map.value.as_map()->size() == 2);

    decoder.append(std::string_view(":12345678901234567890\r\n"));
    auto invalid = decoder.next();
    assert(invalid.status == RespDecodeStatus::protocol_error);
    std::cout << "redis RESP codec tests passed\n";
    return 0;
}
