#pragma once

#include "yuan/redis/resp_codec.h"
#include "yuan/redis/result.h"
#include "yuan/redis/value.h"

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yuan::redis {

namespace detail {

inline std::string format_double(double value)
{
    std::ostringstream oss;
    oss << value;
    return oss.str();
}

inline std::string format_score_bound(double value, bool open)
{
    std::string out = format_double(value);
    return open ? ("(" + out) : out;
}

inline std::string format_lex_bound(std::string bound, bool open)
{
    if (bound == "-" || bound == "+" || bound.empty())
        return bound;
    if (bound.front() == '[' || bound.front() == '(')
        return bound;
    return (open ? "(" : "[") + bound;
}

inline RedisCommand parse_command_line(std::string_view line)
{
    RedisCommand cmd;
    std::vector<std::string> tokens;
    std::string current;
    bool in_quotes = false;
    char quote_char = '\0';
    bool token_started = false;

    for (std::size_t i = 0; i < line.size(); ++i) {
        const char ch = line[i];
        if (in_quotes) {
            if (ch == '\\' && i + 1 < line.size()) {
                current.push_back(line[++i]);
            } else if (ch == quote_char) {
                in_quotes = false;
            } else {
                current.push_back(ch);
            }
        } else {
            if (ch == '"' || ch == '\'') {
                in_quotes = true;
                quote_char = ch;
                token_started = true;
            } else if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
                if (token_started) {
                    tokens.push_back(std::move(current));
                    current.clear();
                    token_started = false;
                }
            } else {
                current.push_back(ch);
                token_started = true;
            }
        }
    }
    if (token_started)
        tokens.push_back(std::move(current));

    if (!tokens.empty()) {
        cmd.name = std::move(tokens.front());
        if (tokens.size() > 1) {
            cmd.arguments.assign(std::make_move_iterator(tokens.begin() + 1),
                                 std::make_move_iterator(tokens.end()));
        }
    }
    return cmd;
}

inline std::vector<RedisCommand> parse_command_lines(const std::vector<std::string> &commands)
{
    std::vector<RedisCommand> parsed;
    parsed.reserve(commands.size());
    for (const auto &line : commands) {
        auto cmd = parse_command_line(line);
        if (!cmd.name.empty())
            parsed.push_back(std::move(cmd));
    }
    return parsed;
}

} // namespace detail

template <typename Derived, typename ResultType>
class RedisCommandsMixin {
protected:
    ResultType exec_cmd(std::string command, std::vector<std::string> arguments = {})
    {
        return static_cast<Derived *>(this)->execute(std::move(command), std::move(arguments));
    }

    ResultType exec_pipeline(std::vector<RedisCommand> commands)
    {
        return static_cast<Derived *>(this)->pipeline(std::move(commands));
    }

public:
    // ==================== Pipeline convenience ====================
    ResultType pipeline(const std::vector<std::string> &commands)
    {
        return exec_pipeline(detail::parse_command_lines(commands));
    }

    // ==================== String commands ====================
    struct SetOptions {
        std::int64_t ex_seconds = 0;
        std::int64_t px_milliseconds = 0;
        std::int64_t exat_seconds = 0;
        std::int64_t pxat_milliseconds = 0;
        bool keepttl = false;
        bool nx = false;
        bool xx = false;
        bool get = false;
    };

    ResultType get(std::string key)
    {
        return exec_cmd("GET", {std::move(key)});
    }

    ResultType mget(const std::vector<std::string> &keys)
    {
        return exec_cmd("MGET", keys);
    }

    ResultType set(std::string key, std::string value)
    {
        return exec_cmd("SET", {std::move(key), std::move(value)});
    }

    ResultType set(std::string key, std::string value, std::int64_t expire_seconds,
                   bool nx = false, bool xx = false)
    {
        std::vector<std::string> args{std::move(key), std::move(value)};
        if (expire_seconds > 0) {
            args.push_back("EX");
            args.push_back(std::to_string(expire_seconds));
        }
        if (nx)
            args.push_back("NX");
        else if (xx)
            args.push_back("XX");
        return exec_cmd("SET", std::move(args));
    }

    ResultType set_with_options(std::string key, std::string value, const SetOptions &opts)
    {
        std::vector<std::string> args{std::move(key), std::move(value)};
        if (opts.nx)
            args.push_back("NX");
        else if (opts.xx)
            args.push_back("XX");
        if (opts.get)
            args.push_back("GET");
        if (opts.ex_seconds > 0) {
            args.push_back("EX");
            args.push_back(std::to_string(opts.ex_seconds));
        } else if (opts.px_milliseconds > 0) {
            args.push_back("PX");
            args.push_back(std::to_string(opts.px_milliseconds));
        } else if (opts.exat_seconds > 0) {
            args.push_back("EXAT");
            args.push_back(std::to_string(opts.exat_seconds));
        } else if (opts.pxat_milliseconds > 0) {
            args.push_back("PXAT");
            args.push_back(std::to_string(opts.pxat_milliseconds));
        } else if (opts.keepttl) {
            args.push_back("KEEPTTL");
        }
        return exec_cmd("SET", std::move(args));
    }

    ResultType setnx(std::string key, std::string value)
    {
        return exec_cmd("SETNX", {std::move(key), std::move(value)});
    }

    ResultType setex(std::string key, std::int64_t seconds, std::string value)
    {
        return exec_cmd("SETEX", {std::move(key), std::to_string(seconds), std::move(value)});
    }

    ResultType psetex(std::string key, std::int64_t milliseconds, std::string value)
    {
        return exec_cmd("PSETEX", {std::move(key), std::to_string(milliseconds), std::move(value)});
    }

    ResultType getset(std::string key, std::string value)
    {
        return exec_cmd("GETSET", {std::move(key), std::move(value)});
    }

    ResultType getdel(std::string key)
    {
        return exec_cmd("GETDEL", {std::move(key)});
    }

    ResultType getex(std::string key, std::int64_t ex_seconds = 0, std::int64_t px_milliseconds = 0, bool persist_key = false)
    {
        std::vector<std::string> args{std::move(key)};
        if (ex_seconds > 0) {
            args.push_back("EX");
            args.push_back(std::to_string(ex_seconds));
        } else if (px_milliseconds > 0) {
            args.push_back("PX");
            args.push_back(std::to_string(px_milliseconds));
        } else if (persist_key) {
            args.push_back("PERSIST");
        }
        return exec_cmd("GETEX", std::move(args));
    }

    ResultType getrange(std::string key, std::int64_t start, std::int64_t end)
    {
        return exec_cmd("GETRANGE", {std::move(key), std::to_string(start), std::to_string(end)});
    }

    ResultType setrange(std::string key, std::int64_t offset, std::string value)
    {
        return exec_cmd("SETRANGE", {std::move(key), std::to_string(offset), std::move(value)});
    }

    ResultType mset(const std::unordered_map<std::string, std::string> &key_values)
    {
        std::vector<std::string> args;
        args.reserve(key_values.size() * 2);
        for (const auto &[k, v] : key_values) {
            args.push_back(k);
            args.push_back(v);
        }
        return exec_cmd("MSET", std::move(args));
    }

    ResultType msetnx(const std::unordered_map<std::string, std::string> &key_values)
    {
        std::vector<std::string> args;
        args.reserve(key_values.size() * 2);
        for (const auto &[k, v] : key_values) {
            args.push_back(k);
            args.push_back(v);
        }
        return exec_cmd("MSETNX", std::move(args));
    }

    ResultType incr(std::string key)
    {
        return exec_cmd("INCR", {std::move(key)});
    }

    ResultType decr(std::string key)
    {
        return exec_cmd("DECR", {std::move(key)});
    }

    ResultType incrby(std::string key, std::int64_t increment)
    {
        return exec_cmd("INCRBY", {std::move(key), std::to_string(increment)});
    }

    ResultType decrby(std::string key, std::int64_t decrement)
    {
        return exec_cmd("DECRBY", {std::move(key), std::to_string(decrement)});
    }

    ResultType incrbyfloat(std::string key, double increment)
    {
        return exec_cmd("INCRBYFLOAT", {std::move(key), detail::format_double(increment)});
    }

    ResultType append(std::string key, std::string value)
    {
        return exec_cmd("APPEND", {std::move(key), std::move(value)});
    }

    ResultType strlen(std::string key)
    {
        return exec_cmd("STRLEN", {std::move(key)});
    }

    // ==================== Key commands ====================
    ResultType del(std::vector<std::string> keys)
    {
        return exec_cmd("DEL", std::move(keys));
    }

    ResultType unlink(std::vector<std::string> keys)
    {
        return exec_cmd("UNLINK", std::move(keys));
    }

    ResultType exists(std::string key)
    {
        return exec_cmd("EXISTS", {std::move(key)});
    }

    ResultType exists(const std::vector<std::string> &keys)
    {
        return exec_cmd("EXISTS", keys);
    }

    ResultType expire(std::string key, std::int64_t seconds)
    {
        return exec_cmd("EXPIRE", {std::move(key), std::to_string(seconds)});
    }

    ResultType expireat(std::string key, std::int64_t unix_time_seconds)
    {
        return exec_cmd("EXPIREAT", {std::move(key), std::to_string(unix_time_seconds)});
    }

    ResultType pexpire(std::string key, std::int64_t milliseconds)
    {
        return exec_cmd("PEXPIRE", {std::move(key), std::to_string(milliseconds)});
    }

    ResultType pexpireat(std::string key, std::int64_t unix_time_milliseconds)
    {
        return exec_cmd("PEXPIREAT", {std::move(key), std::to_string(unix_time_milliseconds)});
    }

    ResultType ttl(std::string key)
    {
        return exec_cmd("TTL", {std::move(key)});
    }

    ResultType pttl(std::string key)
    {
        return exec_cmd("PTTL", {std::move(key)});
    }

    ResultType expiretime(std::string key)
    {
        return exec_cmd("EXPIRETIME", {std::move(key)});
    }

    ResultType pexpiretime(std::string key)
    {
        return exec_cmd("PEXPIRETIME", {std::move(key)});
    }

    ResultType persist(std::string key)
    {
        return exec_cmd("PERSIST", {std::move(key)});
    }

    ResultType touch(const std::vector<std::string> &keys)
    {
        return exec_cmd("TOUCH", keys);
    }

    ResultType randomkey()
    {
        return exec_cmd("RANDOMKEY");
    }

    ResultType move(std::string key, int db)
    {
        return exec_cmd("MOVE", {std::move(key), std::to_string(db)});
    }

    ResultType rename(std::string key, std::string new_key)
    {
        return exec_cmd("RENAME", {std::move(key), std::move(new_key)});
    }

    ResultType renamenx(std::string key, std::string new_key)
    {
        return exec_cmd("RENAMENX", {std::move(key), std::move(new_key)});
    }

    ResultType key_type(std::string key)
    {
        return exec_cmd("TYPE", {std::move(key)});
    }

    ResultType keys(std::string pattern)
    {
        return exec_cmd("KEYS", {std::move(pattern)});
    }

    ResultType scan(std::int64_t cursor, const std::string &match_pattern = "", std::int64_t count = 10,
                    const std::string &type_filter = "")
    {
        std::vector<std::string> args{std::to_string(cursor)};
        if (!match_pattern.empty()) {
            args.push_back("MATCH");
            args.push_back(match_pattern);
        }
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (!type_filter.empty()) {
            args.push_back("TYPE");
            args.push_back(type_filter);
        }
        return exec_cmd("SCAN", std::move(args));
    }

    ResultType copy(std::string source, std::string destination, int db = -1, bool replace = false)
    {
        std::vector<std::string> args{std::move(source), std::move(destination)};
        if (db >= 0) {
            args.push_back("DB");
            args.push_back(std::to_string(db));
        }
        if (replace)
            args.push_back("REPLACE");
        return exec_cmd("COPY", std::move(args));
    }

    ResultType dump(std::string key)
    {
        return exec_cmd("DUMP", {std::move(key)});
    }

    ResultType restore(std::string key, std::int64_t ttl_ms, std::string serialized_value, bool replace = false)
    {
        std::vector<std::string> args{std::move(key), std::to_string(ttl_ms), std::move(serialized_value)};
        if (replace)
            args.push_back("REPLACE");
        return exec_cmd("RESTORE", std::move(args));
    }

    ResultType object_encoding(std::string key)
    {
        return exec_cmd("OBJECT", {"ENCODING", std::move(key)});
    }

    ResultType object_idletime(std::string key)
    {
        return exec_cmd("OBJECT", {"IDLETIME", std::move(key)});
    }

    ResultType object_freq(std::string key)
    {
        return exec_cmd("OBJECT", {"FREQ", std::move(key)});
    }

    // ==================== Hash commands ====================
    ResultType hget(std::string key, std::string field)
    {
        return exec_cmd("HGET", {std::move(key), std::move(field)});
    }

    ResultType hset(std::string key, std::string field, std::string value)
    {
        return exec_cmd("HSET", {std::move(key), std::move(field), std::move(value)});
    }

    ResultType hset(std::string key, const std::unordered_map<std::string, std::string> &field_values)
    {
        std::vector<std::string> args;
        args.reserve(1 + field_values.size() * 2);
        args.push_back(std::move(key));
        for (const auto &[f, v] : field_values) {
            args.push_back(f);
            args.push_back(v);
        }
        return exec_cmd("HSET", std::move(args));
    }

    ResultType hmset(std::string key, const std::unordered_map<std::string, std::string> &field_values)
    {
        std::vector<std::string> args;
        args.reserve(1 + field_values.size() * 2);
        args.push_back(std::move(key));
        for (const auto &[f, v] : field_values) {
            args.push_back(f);
            args.push_back(v);
        }
        return exec_cmd("HMSET", std::move(args));
    }

    ResultType hmget(std::string key, const std::vector<std::string> &fields)
    {
        std::vector<std::string> args;
        args.reserve(1 + fields.size());
        args.push_back(std::move(key));
        args.insert(args.end(), fields.begin(), fields.end());
        return exec_cmd("HMGET", std::move(args));
    }

    ResultType hgetall(std::string key)
    {
        return exec_cmd("HGETALL", {std::move(key)});
    }

    ResultType hdel(std::string key, const std::vector<std::string> &fields)
    {
        std::vector<std::string> args;
        args.reserve(1 + fields.size());
        args.push_back(std::move(key));
        args.insert(args.end(), fields.begin(), fields.end());
        return exec_cmd("HDEL", std::move(args));
    }

    ResultType hlen(std::string key)
    {
        return exec_cmd("HLEN", {std::move(key)});
    }

    ResultType hkeys(std::string key)
    {
        return exec_cmd("HKEYS", {std::move(key)});
    }

    ResultType hvals(std::string key)
    {
        return exec_cmd("HVALS", {std::move(key)});
    }

    ResultType hincrby(std::string key, std::string field, std::int64_t increment)
    {
        return exec_cmd("HINCRBY", {std::move(key), std::move(field), std::to_string(increment)});
    }

    ResultType hincrbyfloat(std::string key, std::string field, double increment)
    {
        return exec_cmd("HINCRBYFLOAT", {std::move(key), std::move(field), detail::format_double(increment)});
    }

    ResultType hexists(std::string key, std::string field)
    {
        return exec_cmd("HEXISTS", {std::move(key), std::move(field)});
    }

    ResultType hsetnx(std::string key, std::string field, std::string value)
    {
        return exec_cmd("HSETNX", {std::move(key), std::move(field), std::move(value)});
    }

    ResultType hstrlen(std::string key, std::string field)
    {
        return exec_cmd("HSTRLEN", {std::move(key), std::move(field)});
    }

    ResultType hrandfield(std::string key, std::int64_t count = 0, bool with_values = false)
    {
        std::vector<std::string> args{std::move(key)};
        if (count != 0) {
            args.push_back(std::to_string(count));
            if (with_values)
                args.push_back("WITHVALUES");
        }
        return exec_cmd("HRANDFIELD", std::move(args));
    }

    ResultType hscan(std::string key, std::int64_t cursor, const std::string &match_pattern = "", std::int64_t count = 10)
    {
        std::vector<std::string> args{std::move(key), std::to_string(cursor)};
        if (!match_pattern.empty()) {
            args.push_back("MATCH");
            args.push_back(match_pattern);
        }
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("HSCAN", std::move(args));
    }

    ResultType hscan(std::string key, std::int64_t cursor, const std::vector<std::string> &match_patterns, std::int64_t count = 10)
    {
        return hscan(std::move(key), cursor, match_patterns.empty() ? std::string{} : match_patterns.front(), count);
    }

    // ==================== List commands ====================
    ResultType lpush(std::string key, std::vector<std::string> values)
    {
        values.insert(values.begin(), std::move(key));
        return exec_cmd("LPUSH", std::move(values));
    }

    ResultType rpush(std::string key, std::vector<std::string> values)
    {
        values.insert(values.begin(), std::move(key));
        return exec_cmd("RPUSH", std::move(values));
    }

    ResultType lpop(std::string key)
    {
        return exec_cmd("LPOP", {std::move(key)});
    }

    ResultType lpop(std::string key, std::int64_t count)
    {
        return exec_cmd("LPOP", {std::move(key), std::to_string(count)});
    }

    ResultType rpop(std::string key)
    {
        return exec_cmd("RPOP", {std::move(key)});
    }

    ResultType rpop(std::string key, std::int64_t count)
    {
        return exec_cmd("RPOP", {std::move(key), std::to_string(count)});
    }

    ResultType lrange(std::string key, std::int64_t start, std::int64_t stop)
    {
        return exec_cmd("LRANGE", {std::move(key), std::to_string(start), std::to_string(stop)});
    }

    ResultType lindex(std::string key, std::int64_t index)
    {
        return exec_cmd("LINDEX", {std::move(key), std::to_string(index)});
    }

    ResultType llen(std::string key)
    {
        return exec_cmd("LLEN", {std::move(key)});
    }

    ResultType lset(std::string key, std::int64_t index, std::string value)
    {
        return exec_cmd("LSET", {std::move(key), std::to_string(index), std::move(value)});
    }

    ResultType lrem(std::string key, std::int64_t count, std::string value)
    {
        return exec_cmd("LREM", {std::move(key), std::to_string(count), std::move(value)});
    }

    ResultType ltrim(std::string key, std::int64_t start, std::int64_t stop)
    {
        return exec_cmd("LTRIM", {std::move(key), std::to_string(start), std::to_string(stop)});
    }

    ResultType linsert(std::string key, std::string pivot, std::string value, bool before)
    {
        return exec_cmd("LINSERT", {std::move(key), before ? "BEFORE" : "AFTER", std::move(pivot), std::move(value)});
    }

    ResultType linsert(std::string key, std::string pivot, const std::vector<std::string> &values, bool before)
    {
        std::vector<std::string> args{std::move(key), before ? "BEFORE" : "AFTER", std::move(pivot)};
        args.insert(args.end(), values.begin(), values.end());
        return exec_cmd("LINSERT", std::move(args));
    }

    ResultType rpoplpush(std::string source, std::string destination)
    {
        return exec_cmd("RPOPLPUSH", {std::move(source), std::move(destination)});
    }

    ResultType brpoplpush(std::string source, std::string destination, int timeout)
    {
        return exec_cmd("BRPOPLPUSH", {std::move(source), std::move(destination), std::to_string(timeout)});
    }

    ResultType blpop(const std::vector<std::string> &keys, int timeout)
    {
        std::vector<std::string> args = keys;
        args.push_back(std::to_string(timeout));
        return exec_cmd("BLPOP", std::move(args));
    }

    ResultType brpop(const std::vector<std::string> &keys, int timeout)
    {
        std::vector<std::string> args = keys;
        args.push_back(std::to_string(timeout));
        return exec_cmd("BRPOP", std::move(args));
    }

    ResultType lpushx(std::string key, std::vector<std::string> values)
    {
        values.insert(values.begin(), std::move(key));
        return exec_cmd("LPUSHX", std::move(values));
    }

    ResultType rpushx(std::string key, std::vector<std::string> values)
    {
        values.insert(values.begin(), std::move(key));
        return exec_cmd("RPUSHX", std::move(values));
    }

    ResultType lmove(std::string source, std::string destination, std::string wherefrom, std::string whereto)
    {
        return exec_cmd("LMOVE", {std::move(source), std::move(destination), std::move(wherefrom), std::move(whereto)});
    }

    ResultType blmove(std::string source, std::string destination, std::string wherefrom, std::string whereto, double timeout)
    {
        return exec_cmd("BLMOVE", {std::move(source), std::move(destination), std::move(wherefrom), std::move(whereto), detail::format_double(timeout)});
    }

    ResultType lpos(std::string key, std::string element, std::int64_t rank = 0, std::int64_t count = -1, std::int64_t maxlen = 0)
    {
        std::vector<std::string> args{std::move(key), std::move(element)};
        if (rank != 0) {
            args.push_back("RANK");
            args.push_back(std::to_string(rank));
        }
        if (count >= 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (maxlen > 0) {
            args.push_back("MAXLEN");
            args.push_back(std::to_string(maxlen));
        }
        return exec_cmd("LPOS", std::move(args));
    }

    // ==================== Set commands ====================
    ResultType sadd(std::string key, std::vector<std::string> members)
    {
        members.insert(members.begin(), std::move(key));
        return exec_cmd("SADD", std::move(members));
    }

    ResultType srem(std::string key, std::vector<std::string> members)
    {
        members.insert(members.begin(), std::move(key));
        return exec_cmd("SREM", std::move(members));
    }

    ResultType smembers(std::string key)
    {
        return exec_cmd("SMEMBERS", {std::move(key)});
    }

    ResultType sismember(std::string key, std::string member)
    {
        return exec_cmd("SISMEMBER", {std::move(key), std::move(member)});
    }

    ResultType smismember(std::string key, const std::vector<std::string> &members)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), members.begin(), members.end());
        return exec_cmd("SMISMEMBER", std::move(args));
    }

    ResultType sintercard(const std::vector<std::string> &keys, std::int64_t limit = 0)
    {
        std::vector<std::string> args{std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (limit > 0) {
            args.push_back("LIMIT");
            args.push_back(std::to_string(limit));
        }
        return exec_cmd("SINTERCARD", std::move(args));
    }

    ResultType scard(std::string key)
    {
        return exec_cmd("SCARD", {std::move(key)});
    }

    ResultType srandmember(std::string key)
    {
        return exec_cmd("SRANDMEMBER", {std::move(key)});
    }

    ResultType srandmember(std::string key, int count)
    {
        return exec_cmd("SRANDMEMBER", {std::move(key), std::to_string(count)});
    }

    ResultType spop(std::string key)
    {
        return exec_cmd("SPOP", {std::move(key)});
    }

    ResultType spop(std::string key, int count)
    {
        return exec_cmd("SPOP", {std::move(key), std::to_string(count)});
    }

    ResultType smove(std::string source, std::string destination, std::string member)
    {
        return exec_cmd("SMOVE", {std::move(source), std::move(destination), std::move(member)});
    }

    ResultType sscan(std::string key, std::int64_t cursor, const std::string &match_pattern = "", std::int64_t count = 10)
    {
        std::vector<std::string> args{std::move(key), std::to_string(cursor)};
        if (!match_pattern.empty()) {
            args.push_back("MATCH");
            args.push_back(match_pattern);
        }
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("SSCAN", std::move(args));
    }

    ResultType sscan(std::string key, std::int64_t cursor, const std::vector<std::string> &match_patterns, std::int64_t count = 10)
    {
        return sscan(std::move(key), cursor, match_patterns.empty() ? std::string{} : match_patterns.front(), count);
    }

    ResultType sdiff(const std::vector<std::string> &keys)
    {
        return exec_cmd("SDIFF", keys);
    }

    ResultType sdiffstore(std::string destination, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args;
        args.reserve(1 + keys.size());
        args.push_back(std::move(destination));
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("SDIFFSTORE", std::move(args));
    }

    ResultType sinter(const std::vector<std::string> &keys)
    {
        return exec_cmd("SINTER", keys);
    }

    ResultType sinterstore(std::string destination, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args;
        args.reserve(1 + keys.size());
        args.push_back(std::move(destination));
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("SINTERSTORE", std::move(args));
    }

    ResultType sunion(const std::vector<std::string> &keys)
    {
        return exec_cmd("SUNION", keys);
    }

    ResultType sunionstore(std::string destination, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args;
        args.reserve(1 + keys.size());
        args.push_back(std::move(destination));
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("SUNIONSTORE", std::move(args));
    }

    // ==================== ZSet commands ====================
    ResultType zadd(std::string key, const std::unordered_map<std::string, double> &member_scores,
                    bool nx = false, bool xx = false, bool ch = false, bool incr_opt = false)
    {
        std::vector<std::string> args;
        args.reserve(5 + member_scores.size() * 2);
        args.push_back(std::move(key));
        if (nx)
            args.push_back("NX");
        else if (xx)
            args.push_back("XX");
        if (ch)
            args.push_back("CH");
        if (incr_opt)
            args.push_back("INCR");
        for (const auto &[member, score] : member_scores) {
            args.push_back(detail::format_double(score));
            args.push_back(member);
        }
        return exec_cmd("ZADD", std::move(args));
    }

    ResultType zrem(std::string key, const std::vector<std::string> &members)
    {
        std::vector<std::string> args;
        args.reserve(1 + members.size());
        args.push_back(std::move(key));
        args.insert(args.end(), members.begin(), members.end());
        return exec_cmd("ZREM", std::move(args));
    }

    ResultType zrange(std::string key, std::int64_t start, std::int64_t stop, bool with_scores = false)
    {
        std::vector<std::string> args{std::move(key), std::to_string(start), std::to_string(stop)};
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZRANGE", std::move(args));
    }

    ResultType zrevrange(std::string key, std::int64_t start, std::int64_t stop, bool with_scores = false)
    {
        std::vector<std::string> args{std::move(key), std::to_string(start), std::to_string(stop)};
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZREVRANGE", std::move(args));
    }

    ResultType zrangebyscore(std::string key, double min, double max, bool with_scores = false,
                             bool min_open = false, bool max_open = false,
                             std::int64_t offset = 0, std::int64_t count = -1)
    {
        std::vector<std::string> args{
            std::move(key),
            detail::format_score_bound(min, min_open),
            detail::format_score_bound(max, max_open)
        };
        if (with_scores)
            args.push_back("WITHSCORES");
        if (count >= 0) {
            args.push_back("LIMIT");
            args.push_back(std::to_string(offset));
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZRANGEBYSCORE", std::move(args));
    }

    ResultType zrevrangebyscore(std::string key, double max, double min, bool with_scores = false,
                                bool min_open = false, bool max_open = false,
                                std::int64_t offset = 0, std::int64_t count = -1)
    {
        std::vector<std::string> args{
            std::move(key),
            detail::format_score_bound(max, max_open),
            detail::format_score_bound(min, min_open)
        };
        if (with_scores)
            args.push_back("WITHSCORES");
        if (count >= 0) {
            args.push_back("LIMIT");
            args.push_back(std::to_string(offset));
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZREVRANGEBYSCORE", std::move(args));
    }

    ResultType zrank(std::string key, std::string member)
    {
        return exec_cmd("ZRANK", {std::move(key), std::move(member)});
    }

    ResultType zrevrank(std::string key, std::string member)
    {
        return exec_cmd("ZREVRANK", {std::move(key), std::move(member)});
    }

    ResultType zcard(std::string key)
    {
        return exec_cmd("ZCARD", {std::move(key)});
    }

    ResultType zscore(std::string key, std::string member)
    {
        return exec_cmd("ZSCORE", {std::move(key), std::move(member)});
    }

    ResultType zincrby(std::string key, std::string member, double increment)
    {
        return exec_cmd("ZINCRBY", {std::move(key), detail::format_double(increment), std::move(member)});
    }

    ResultType zcount(std::string key, double min, double max, bool min_open = false, bool max_open = false)
    {
        return exec_cmd("ZCOUNT", {
            std::move(key),
            detail::format_score_bound(min, min_open),
            detail::format_score_bound(max, max_open)
        });
    }

    ResultType zremrangebyrank(std::string key, std::int64_t start, std::int64_t stop)
    {
        return exec_cmd("ZREMRANGEBYRANK", {std::move(key), std::to_string(start), std::to_string(stop)});
    }

    ResultType zremrangebyscore(std::string key, double min, double max, bool min_open = false, bool max_open = false)
    {
        return exec_cmd("ZREMRANGEBYSCORE", {
            std::move(key),
            detail::format_score_bound(min, min_open),
            detail::format_score_bound(max, max_open)
        });
    }

    ResultType zunionstore(std::string destination, const std::vector<std::string> &keys,
                           const std::vector<double> &weights = {}, const std::string &aggregate = "SUM")
    {
        std::vector<std::string> args{std::move(destination), std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (!weights.empty()) {
            args.push_back("WEIGHTS");
            for (double w : weights)
                args.push_back(detail::format_double(w));
        }
        if (!aggregate.empty()) {
            args.push_back("AGGREGATE");
            args.push_back(aggregate);
        }
        return exec_cmd("ZUNIONSTORE", std::move(args));
    }

    ResultType zinterstore(std::string destination, const std::vector<std::string> &keys,
                           const std::vector<double> &weights = {}, const std::string &aggregate = "SUM")
    {
        std::vector<std::string> args{std::move(destination), std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (!weights.empty()) {
            args.push_back("WEIGHTS");
            for (double w : weights)
                args.push_back(detail::format_double(w));
        }
        if (!aggregate.empty()) {
            args.push_back("AGGREGATE");
            args.push_back(aggregate);
        }
        return exec_cmd("ZINTERSTORE", std::move(args));
    }

    ResultType zscan(std::string key, std::int64_t cursor, const std::string &match_pattern = "", std::int64_t count = 10)
    {
        std::vector<std::string> args{std::move(key), std::to_string(cursor)};
        if (!match_pattern.empty()) {
            args.push_back("MATCH");
            args.push_back(match_pattern);
        }
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZSCAN", std::move(args));
    }

    ResultType zscan(std::string key, std::int64_t cursor, const std::vector<std::string> &match_patterns, std::int64_t count = 10)
    {
        return zscan(std::move(key), cursor, match_patterns.empty() ? std::string{} : match_patterns.front(), count);
    }

    ResultType zrangebylex(std::string key, std::string min, std::string max,
                           bool min_open = false, bool max_open = false,
                           std::int64_t offset = 0, std::int64_t count = -1)
    {
        std::vector<std::string> args{
            std::move(key),
            detail::format_lex_bound(std::move(min), min_open),
            detail::format_lex_bound(std::move(max), max_open)
        };
        if (count >= 0) {
            args.push_back("LIMIT");
            args.push_back(std::to_string(offset));
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZRANGEBYLEX", std::move(args));
    }

    ResultType zrevrangebylex(std::string key, std::string max, std::string min,
                              bool min_open = false, bool max_open = false,
                              std::int64_t offset = 0, std::int64_t count = -1)
    {
        std::vector<std::string> args{
            std::move(key),
            detail::format_lex_bound(std::move(max), max_open),
            detail::format_lex_bound(std::move(min), min_open)
        };
        if (count >= 0) {
            args.push_back("LIMIT");
            args.push_back(std::to_string(offset));
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZREVRANGEBYLEX", std::move(args));
    }

    ResultType zlexcount(std::string key, std::string min, std::string max, bool min_open = false, bool max_open = false)
    {
        return exec_cmd("ZLEXCOUNT", {
            std::move(key),
            detail::format_lex_bound(std::move(min), min_open),
            detail::format_lex_bound(std::move(max), max_open)
        });
    }

    ResultType zremrangebylex(std::string key, std::string min, std::string max, bool min_open = false, bool max_open = false)
    {
        return exec_cmd("ZREMRANGEBYLEX", {
            std::move(key),
            detail::format_lex_bound(std::move(min), min_open),
            detail::format_lex_bound(std::move(max), max_open)
        });
    }

    ResultType zpopmin(std::string key)
    {
        return exec_cmd("ZPOPMIN", {std::move(key)});
    }

    ResultType zpopmin(std::string key, std::int64_t count)
    {
        return exec_cmd("ZPOPMIN", {std::move(key), std::to_string(count)});
    }

    ResultType zpopmax(std::string key)
    {
        return exec_cmd("ZPOPMAX", {std::move(key)});
    }

    ResultType zpopmax(std::string key, std::int64_t count)
    {
        return exec_cmd("ZPOPMAX", {std::move(key), std::to_string(count)});
    }

    ResultType bzpopmin(std::string key, int timeout)
    {
        return exec_cmd("BZPOPMIN", {std::move(key), std::to_string(timeout)});
    }

    ResultType bzpopmin(const std::vector<std::string> &keys, int timeout)
    {
        std::vector<std::string> args = keys;
        args.push_back(std::to_string(timeout));
        return exec_cmd("BZPOPMIN", std::move(args));
    }

    ResultType bzpopmax(std::string key, int timeout)
    {
        return exec_cmd("BZPOPMAX", {std::move(key), std::to_string(timeout)});
    }

    ResultType bzpopmax(const std::vector<std::string> &keys, int timeout)
    {
        std::vector<std::string> args = keys;
        args.push_back(std::to_string(timeout));
        return exec_cmd("BZPOPMAX", std::move(args));
    }

    ResultType zrandmember(std::string key, int count, bool with_scores = false)
    {
        std::vector<std::string> args{std::move(key), std::to_string(count)};
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZRANDMEMBER", std::move(args));
    }

    ResultType zmscore(std::string key, const std::vector<std::string> &members)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), members.begin(), members.end());
        return exec_cmd("ZMSCORE", std::move(args));
    }

    ResultType zmpop(const std::vector<std::string> &keys, bool pop_min = true, std::int64_t count = -1)
    {
        std::vector<std::string> args{std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        args.push_back(pop_min ? "MIN" : "MAX");
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("ZMPOP", std::move(args));
    }

    ResultType zdiff(const std::vector<std::string> &keys, bool with_scores = false)
    {
        std::vector<std::string> args{std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZDIFF", std::move(args));
    }

    ResultType zdiffstore(std::string destination, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args{std::move(destination), std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("ZDIFFSTORE", std::move(args));
    }

    ResultType zinter(const std::vector<std::string> &keys, const std::vector<double> &weights = {},
                      const std::string &aggregate = "", bool with_scores = false)
    {
        std::vector<std::string> args{std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (!weights.empty()) {
            args.push_back("WEIGHTS");
            for (double w : weights)
                args.push_back(detail::format_double(w));
        }
        if (!aggregate.empty()) {
            args.push_back("AGGREGATE");
            args.push_back(aggregate);
        }
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZINTER", std::move(args));
    }

    ResultType zunion(const std::vector<std::string> &keys, const std::vector<double> &weights = {},
                      const std::string &aggregate = "", bool with_scores = false)
    {
        std::vector<std::string> args{std::to_string(keys.size())};
        args.insert(args.end(), keys.begin(), keys.end());
        if (!weights.empty()) {
            args.push_back("WEIGHTS");
            for (double w : weights)
                args.push_back(detail::format_double(w));
        }
        if (!aggregate.empty()) {
            args.push_back("AGGREGATE");
            args.push_back(aggregate);
        }
        if (with_scores)
            args.push_back("WITHSCORES");
        return exec_cmd("ZUNION", std::move(args));
    }

    // ==================== Server & Connection commands ====================
    ResultType auth(std::string password)
    {
        return exec_cmd("AUTH", {std::move(password)});
    }

    ResultType auth(std::string username, std::string password)
    {
        return exec_cmd("AUTH", {std::move(username), std::move(password)});
    }

    ResultType info(std::string section = "")
    {
        if (section.empty())
            return exec_cmd("INFO");
        return exec_cmd("INFO", {std::move(section)});
    }

    ResultType ping()
    {
        return exec_cmd("PING");
    }

    ResultType ping(std::string message)
    {
        return exec_cmd("PING", {std::move(message)});
    }

    ResultType echo(std::string message)
    {
        return exec_cmd("ECHO", {std::move(message)});
    }

    ResultType select(int index)
    {
        return exec_cmd("SELECT", {std::to_string(index)});
    }

    ResultType quit()
    {
        return exec_cmd("QUIT");
    }

    ResultType swapdb(int index1, int index2)
    {
        return exec_cmd("SWAPDB", {std::to_string(index1), std::to_string(index2)});
    }

    ResultType time()
    {
        return exec_cmd("TIME");
    }

    ResultType wait(int numreplicas, int timeout)
    {
        return exec_cmd("WAIT", {std::to_string(numreplicas), std::to_string(timeout)});
    }

    ResultType bgrewriteaof()
    {
        return exec_cmd("BGREWRITEAOF");
    }

    ResultType bgsave()
    {
        return exec_cmd("BGSAVE");
    }

    ResultType client_getname()
    {
        return exec_cmd("CLIENT", {"GETNAME"});
    }

    ResultType client_id()
    {
        return exec_cmd("CLIENT", {"ID"});
    }

    ResultType client_list()
    {
        return exec_cmd("CLIENT", {"LIST"});
    }

    ResultType client_pause(int timeout)
    {
        return exec_cmd("CLIENT", {"PAUSE", std::to_string(timeout)});
    }

    ResultType client_reply(std::string mode)
    {
        return exec_cmd("CLIENT", {"REPLY", std::move(mode)});
    }

    ResultType client_setname(std::string name)
    {
        return exec_cmd("CLIENT", {"SETNAME", std::move(name)});
    }

    ResultType client_unblock(int id)
    {
        return exec_cmd("CLIENT", {"UNBLOCK", std::to_string(id)});
    }

    ResultType command()
    {
        return exec_cmd("COMMAND");
    }

    ResultType command_count()
    {
        return exec_cmd("COMMAND", {"COUNT"});
    }

    ResultType command_getkeys(const std::vector<std::string> &command_args = {})
    {
        std::vector<std::string> args{"GETKEYS"};
        args.insert(args.end(), command_args.begin(), command_args.end());
        return exec_cmd("COMMAND", std::move(args));
    }

    ResultType command_info(const std::vector<std::string> &commands)
    {
        std::vector<std::string> args{"INFO"};
        args.insert(args.end(), commands.begin(), commands.end());
        return exec_cmd("COMMAND", std::move(args));
    }

    ResultType config_get(std::string parameter)
    {
        return exec_cmd("CONFIG", {"GET", std::move(parameter)});
    }

    ResultType config_rewrite()
    {
        return exec_cmd("CONFIG", {"REWRITE"});
    }

    ResultType config_set(std::string parameter, std::string value)
    {
        return exec_cmd("CONFIG", {"SET", std::move(parameter), std::move(value)});
    }

    ResultType config_resetstat()
    {
        return exec_cmd("CONFIG", {"RESETSTAT"});
    }

    ResultType dbsize()
    {
        return exec_cmd("DBSIZE");
    }

    ResultType debug_object(std::string key)
    {
        return exec_cmd("DEBUG", {"OBJECT", std::move(key)});
    }

    ResultType debug_segfault()
    {
        return exec_cmd("DEBUG", {"SEGFAULT"});
    }

    ResultType flushall(bool async = false)
    {
        if (async)
            return exec_cmd("FLUSHALL", {"ASYNC"});
        return exec_cmd("FLUSHALL");
    }

    ResultType flushdb(bool async = false)
    {
        if (async)
            return exec_cmd("FLUSHDB", {"ASYNC"});
        return exec_cmd("FLUSHDB");
    }

    ResultType lastsave()
    {
        return exec_cmd("LASTSAVE");
    }

    ResultType monitor()
    {
        return exec_cmd("MONITOR");
    }

    ResultType role()
    {
        return exec_cmd("ROLE");
    }

    ResultType save()
    {
        return exec_cmd("SAVE");
    }

    ResultType shutdown(const std::vector<std::string> &modifiers = {})
    {
        return exec_cmd("SHUTDOWN", modifiers);
    }

    // ==================== Stream commands ====================
    ResultType xack(std::string key, std::string group, const std::vector<std::string> &ids)
    {
        std::vector<std::string> args{std::move(key), std::move(group)};
        args.insert(args.end(), ids.begin(), ids.end());
        return exec_cmd("XACK", std::move(args));
    }

    ResultType xadd(std::string key, std::string id, const std::vector<std::string> &fields)
    {
        std::vector<std::string> args{std::move(key), std::move(id)};
        args.insert(args.end(), fields.begin(), fields.end());
        return exec_cmd("XADD", std::move(args));
    }

    ResultType xclaim(std::string key, std::string group, std::string consumer,
                      std::int64_t min_idle_time, const std::vector<std::string> &ids,
                      std::int64_t idle_time = -1, bool just_id = false)
    {
        std::vector<std::string> args{std::move(key), std::move(group), std::move(consumer), std::to_string(min_idle_time)};
        args.insert(args.end(), ids.begin(), ids.end());
        if (idle_time >= 0) {
            args.push_back("IDLE");
            args.push_back(std::to_string(idle_time));
        }
        if (just_id)
            args.push_back("JUSTID");
        return exec_cmd("XCLAIM", std::move(args));
    }

    ResultType xdel(std::string key, const std::vector<std::string> &ids)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), ids.begin(), ids.end());
        return exec_cmd("XDEL", std::move(args));
    }

    ResultType xgroup_create(std::string key, std::string group, std::string id, bool mkstream = false)
    {
        std::vector<std::string> args{"CREATE", std::move(key), std::move(group), std::move(id)};
        if (mkstream)
            args.push_back("MKSTREAM");
        return exec_cmd("XGROUP", std::move(args));
    }

    ResultType xgroup_setid(std::string key, std::string group, std::string id)
    {
        return exec_cmd("XGROUP", {"SETID", std::move(key), std::move(group), std::move(id)});
    }

    ResultType xgroup_destroy(std::string key, std::string group)
    {
        return exec_cmd("XGROUP", {"DESTROY", std::move(key), std::move(group)});
    }

    ResultType xgroup_delconsumer(std::string key, std::string group, std::string consumer)
    {
        return exec_cmd("XGROUP", {"DELCONSUMER", std::move(key), std::move(group), std::move(consumer)});
    }

    ResultType xinfo_stream(std::string key)
    {
        return exec_cmd("XINFO", {"STREAM", std::move(key)});
    }

    ResultType xinfo_groups(std::string key)
    {
        return exec_cmd("XINFO", {"GROUPS", std::move(key)});
    }

    ResultType xinfo_consumers(std::string key, std::string group)
    {
        return exec_cmd("XINFO", {"CONSUMERS", std::move(key), std::move(group)});
    }

    ResultType xlen(std::string key)
    {
        return exec_cmd("XLEN", {std::move(key)});
    }

    ResultType xpending(std::string key, std::string group)
    {
        return exec_cmd("XPENDING", {std::move(key), std::move(group)});
    }

    ResultType xpending(std::string key, std::string group, std::string start, std::string end,
                        int count, std::string consumer = "")
    {
        std::vector<std::string> args{std::move(key), std::move(group), std::move(start), std::move(end), std::to_string(count)};
        if (!consumer.empty())
            args.push_back(std::move(consumer));
        return exec_cmd("XPENDING", std::move(args));
    }

    ResultType xrange(std::string key, std::string start, std::string end, int count = -1)
    {
        std::vector<std::string> args{std::move(key), std::move(start), std::move(end)};
        if (count >= 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("XRANGE", std::move(args));
    }

    ResultType xrevrange(std::string key, std::string end, std::string start, int count = -1)
    {
        std::vector<std::string> args{std::move(key), std::move(end), std::move(start)};
        if (count >= 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        return exec_cmd("XREVRANGE", std::move(args));
    }

    ResultType xread(const std::vector<std::string> &streams, int count = -1, bool block = false, int block_time = 0)
    {
        std::vector<std::string> args;
        if (count >= 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (block) {
            args.push_back("BLOCK");
            args.push_back(std::to_string(block_time));
        }
        args.push_back("STREAMS");
        args.insert(args.end(), streams.begin(), streams.end());
        return exec_cmd("XREAD", std::move(args));
    }

    ResultType xreadgroup(std::string group, std::string consumer, const std::vector<std::string> &streams,
                          int count = -1, bool block = false, int block_time = 0)
    {
        std::vector<std::string> args{"GROUP", std::move(group), std::move(consumer)};
        if (count >= 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (block) {
            args.push_back("BLOCK");
            args.push_back(std::to_string(block_time));
        }
        args.push_back("STREAMS");
        args.insert(args.end(), streams.begin(), streams.end());
        return exec_cmd("XREADGROUP", std::move(args));
    }

    ResultType xtrim(std::string key, std::int64_t max_len, bool approximate = false)
    {
        std::vector<std::string> args{std::move(key), "MAXLEN"};
        if (approximate)
            args.push_back("~");
        args.push_back(std::to_string(max_len));
        return exec_cmd("XTRIM", std::move(args));
    }

    // ==================== Bitmap & Geo commands ====================
    ResultType setbit(std::string key, std::int64_t offset, int value)
    {
        return exec_cmd("SETBIT", {std::move(key), std::to_string(offset), std::to_string(value)});
    }

    ResultType getbit(std::string key, std::int64_t offset)
    {
        return exec_cmd("GETBIT", {std::move(key), std::to_string(offset)});
    }

    ResultType bitcount(std::string key, std::int64_t start = 0, std::int64_t end = -1)
    {
        return exec_cmd("BITCOUNT", {std::move(key), std::to_string(start), std::to_string(end)});
    }

    ResultType bitop_and(std::string destkey, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args{"AND", std::move(destkey)};
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("BITOP", std::move(args));
    }

    ResultType bitop_or(std::string destkey, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args{"OR", std::move(destkey)};
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("BITOP", std::move(args));
    }

    ResultType bitop_xor(std::string destkey, const std::vector<std::string> &keys)
    {
        std::vector<std::string> args{"XOR", std::move(destkey)};
        args.insert(args.end(), keys.begin(), keys.end());
        return exec_cmd("BITOP", std::move(args));
    }

    ResultType bitop_not(std::string destkey, std::string key)
    {
        return exec_cmd("BITOP", {"NOT", std::move(destkey), std::move(key)});
    }

    ResultType bitpos(std::string key, int bit, std::int64_t start = 0, std::int64_t end = -1)
    {
        return exec_cmd("BITPOS", {std::move(key), std::to_string(bit), std::to_string(start), std::to_string(end)});
    }

    ResultType bitfield(std::string key, const std::vector<std::string> &subcommands)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), subcommands.begin(), subcommands.end());
        return exec_cmd("BITFIELD", std::move(args));
    }

    ResultType bitfield_ro(std::string key, const std::vector<std::string> &subcommands)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), subcommands.begin(), subcommands.end());
        return exec_cmd("BITFIELD_RO", std::move(args));
    }

    ResultType bitfield_rw(std::string key, const std::vector<std::string> &subcommands)
    {
        return bitfield(std::move(key), subcommands);
    }

    ResultType bitfield_incrby(std::string key, std::int64_t offset, std::int64_t increment)
    {
        return exec_cmd("BITFIELD", {std::move(key), "INCRBY", "i64", std::to_string(offset), std::to_string(increment)});
    }

    ResultType bitfield_incrby_i64_with_overflow(std::string key, std::int64_t offset, std::int64_t increment, std::string overflow)
    {
        return exec_cmd("BITFIELD", {std::move(key), "OVERFLOW", std::move(overflow), "INCRBY", "i64", std::to_string(offset), std::to_string(increment)});
    }

    ResultType bitfield_set_i64(std::string key, std::int64_t offset, std::string value)
    {
        return exec_cmd("BITFIELD", {std::move(key), "SET", "i64", std::to_string(offset), std::move(value)});
    }

    ResultType bitfield_get(std::string key, std::int64_t offset, std::int64_t length)
    {
        return exec_cmd("BITFIELD", {std::move(key), "GET", "u" + std::to_string(length), std::to_string(offset)});
    }

    ResultType bitfield_set(std::string key, std::int64_t offset, std::string value)
    {
        return exec_cmd("BITFIELD", {std::move(key), "SET", "u8", std::to_string(offset), std::move(value)});
    }

    ResultType geoadd(std::string key, const std::vector<std::tuple<double, double, std::string>> &members)
    {
        std::vector<std::string> args{std::move(key)};
        args.reserve(1 + members.size() * 3);
        for (const auto &[lon, lat, member] : members) {
            args.push_back(detail::format_double(lon));
            args.push_back(detail::format_double(lat));
            args.push_back(member);
        }
        return exec_cmd("GEOADD", std::move(args));
    }

    ResultType geodist(std::string key, std::string member1, std::string member2, const std::string &unit = "m")
    {
        return exec_cmd("GEODIST", {std::move(key), std::move(member1), std::move(member2), unit});
    }

    ResultType geohash(std::string key, const std::vector<std::string> &members)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), members.begin(), members.end());
        return exec_cmd("GEOHASH", std::move(args));
    }

    ResultType geopos(std::string key, const std::vector<std::string> &members)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), members.begin(), members.end());
        return exec_cmd("GEOPOS", std::move(args));
    }

    ResultType georadius(std::string key, double longitude, double latitude, double radius,
                         const std::string &unit = "m", std::int64_t count = -1,
                         bool with_coord = false, bool with_dist = false, bool with_hash = false,
                         const std::string &sort = "", std::string store_key = "")
    {
        std::vector<std::string> args{
            std::move(key),
            detail::format_double(longitude),
            detail::format_double(latitude),
            detail::format_double(radius),
            unit
        };
        if (with_coord)
            args.push_back("WITHCOORD");
        if (with_dist)
            args.push_back("WITHDIST");
        if (with_hash)
            args.push_back("WITHHASH");
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (!sort.empty())
            args.push_back(sort);
        if (!store_key.empty()) {
            args.push_back("STORE");
            args.push_back(std::move(store_key));
        }
        return exec_cmd("GEORADIUS", std::move(args));
    }

    ResultType georadiusbymember(std::string key, std::string member, double radius,
                                 const std::string &unit = "m", std::int64_t count = -1,
                                 bool with_coord = false, bool with_dist = false, bool with_hash = false,
                                 const std::string &sort = "", std::string store_key = "")
    {
        std::vector<std::string> args{
            std::move(key),
            std::move(member),
            detail::format_double(radius),
            unit
        };
        if (with_coord)
            args.push_back("WITHCOORD");
        if (with_dist)
            args.push_back("WITHDIST");
        if (with_hash)
            args.push_back("WITHHASH");
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (!sort.empty())
            args.push_back(sort);
        if (!store_key.empty()) {
            args.push_back("STORE");
            args.push_back(std::move(store_key));
        }
        return exec_cmd("GEORADIUSBYMEMBER", std::move(args));
    }

    // ==================== Transaction & Lua Script commands ====================
    ResultType multi()
    {
        return exec_cmd("MULTI");
    }

    ResultType exec()
    {
        return exec_cmd("EXEC");
    }

    ResultType discard()
    {
        return exec_cmd("DISCARD");
    }

    ResultType watch(const std::vector<std::string> &keys)
    {
        return exec_cmd("WATCH", keys);
    }

    ResultType unwatch()
    {
        return exec_cmd("UNWATCH");
    }

    ResultType eval(std::string script, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(script));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("EVAL", std::move(cmd_args));
    }

    ResultType evalsha(std::string sha1, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(sha1));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("EVALSHA", std::move(cmd_args));
    }

    ResultType script_load(std::string script)
    {
        return exec_cmd("SCRIPT", {"LOAD", std::move(script)});
    }

    ResultType script_exists(const std::string &sha1)
    {
        return exec_cmd("SCRIPT", {"EXISTS", sha1});
    }

    ResultType script_exists(const std::vector<std::string> &sha1s)
    {
        std::vector<std::string> args{"EXISTS"};
        args.insert(args.end(), sha1s.begin(), sha1s.end());
        return exec_cmd("SCRIPT", std::move(args));
    }

    ResultType script_flush()
    {
        return exec_cmd("SCRIPT", {"FLUSH"});
    }

    ResultType script_flush_with_args(const std::vector<std::string> &flush_args)
    {
        std::vector<std::string> args{"FLUSH"};
        args.insert(args.end(), flush_args.begin(), flush_args.end());
        return exec_cmd("SCRIPT", std::move(args));
    }

    ResultType script_kill()
    {
        return exec_cmd("SCRIPT", {"KILL"});
    }

    // ==================== Pub/Sub publish ====================
    ResultType publish(std::string channel, std::string message)
    {
        return exec_cmd("PUBLISH", {std::move(channel), std::move(message)});
    }

    ResultType spublish(std::string channel, std::string message)
    {
        return exec_cmd("SPUBLISH", {std::move(channel), std::move(message)});
    }

    ResultType pubsub_channels(std::string pattern = "")
    {
        if (pattern.empty())
            return exec_cmd("PUBSUB", {"CHANNELS"});
        return exec_cmd("PUBSUB", {"CHANNELS", std::move(pattern)});
    }

    ResultType pubsub_numsub(const std::vector<std::string> &channels = {})
    {
        std::vector<std::string> args{"NUMSUB"};
        args.insert(args.end(), channels.begin(), channels.end());
        return exec_cmd("PUBSUB", std::move(args));
    }

    ResultType pubsub_numpat()
    {
        return exec_cmd("PUBSUB", {"NUMPAT"});
    }

    // ==================== HyperLogLog commands ====================
    ResultType pfadd(std::string key, const std::vector<std::string> &elements)
    {
        std::vector<std::string> args{std::move(key)};
        args.insert(args.end(), elements.begin(), elements.end());
        return exec_cmd("PFADD", std::move(args));
    }

    ResultType pfcount(const std::vector<std::string> &keys)
    {
        return exec_cmd("PFCOUNT", keys);
    }

    ResultType pfmerge(std::string destkey, const std::vector<std::string> &sourcekeys)
    {
        std::vector<std::string> args{std::move(destkey)};
        args.insert(args.end(), sourcekeys.begin(), sourcekeys.end());
        return exec_cmd("PFMERGE", std::move(args));
    }

    // ==================== Modern Geo, Stream, Server, ACL, Cluster, Functions ====================
    ResultType geosearch(std::string key, double longitude, double latitude, double radius,
                         const std::string &unit = "m", std::int64_t count = -1,
                         bool with_coord = false, bool with_dist = false, bool with_hash = false,
                         const std::string &sort = "")
    {
        std::vector<std::string> args{
            std::move(key), "FROMLONLAT",
            detail::format_double(longitude), detail::format_double(latitude),
            "BYRADIUS", detail::format_double(radius), unit
        };
        if (!sort.empty())
            args.push_back(sort);
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (with_coord)
            args.push_back("WITHCOORD");
        if (with_dist)
            args.push_back("WITHDIST");
        if (with_hash)
            args.push_back("WITHHASH");
        return exec_cmd("GEOSEARCH", std::move(args));
    }

    ResultType xautoclaim(std::string key, std::string group, std::string consumer,
                          std::int64_t min_idle_time, std::string start, std::int64_t count = -1,
                          bool just_id = false)
    {
        std::vector<std::string> args{
            std::move(key), std::move(group), std::move(consumer),
            std::to_string(min_idle_time), std::move(start)
        };
        if (count > 0) {
            args.push_back("COUNT");
            args.push_back(std::to_string(count));
        }
        if (just_id)
            args.push_back("JUSTID");
        return exec_cmd("XAUTOCLAIM", std::move(args));
    }

    ResultType xgroup_createconsumer(std::string key, std::string group, std::string consumer)
    {
        return exec_cmd("XGROUP", {"CREATECONSUMER", std::move(key), std::move(group), std::move(consumer)});
    }

    ResultType hello(int proto_ver = 3, std::string username = "", std::string password = "", std::string client_name = "")
    {
        std::vector<std::string> args{std::to_string(proto_ver)};
        if (!password.empty()) {
            args.push_back("AUTH");
            args.push_back(username.empty() ? "default" : std::move(username));
            args.push_back(std::move(password));
        }
        if (!client_name.empty()) {
            args.push_back("SETNAME");
            args.push_back(std::move(client_name));
        }
        return exec_cmd("HELLO", std::move(args));
    }

    ResultType client_info()
    {
        return exec_cmd("CLIENT", {"INFO"});
    }

    ResultType acl_whoami()
    {
        return exec_cmd("ACL", {"WHOAMI"});
    }

    ResultType acl_list()
    {
        return exec_cmd("ACL", {"LIST"});
    }

    ResultType slowlog_get(std::int64_t count = -1)
    {
        if (count >= 0)
            return exec_cmd("SLOWLOG", {"GET", std::to_string(count)});
        return exec_cmd("SLOWLOG", {"GET"});
    }

    ResultType slowlog_len()
    {
        return exec_cmd("SLOWLOG", {"LEN"});
    }

    ResultType slowlog_reset()
    {
        return exec_cmd("SLOWLOG", {"RESET"});
    }

    ResultType memory_usage(std::string key, std::int64_t samples = 0)
    {
        std::vector<std::string> args{"USAGE", std::move(key)};
        if (samples > 0) {
            args.push_back("SAMPLES");
            args.push_back(std::to_string(samples));
        }
        return exec_cmd("MEMORY", std::move(args));
    }

    ResultType cluster_info()
    {
        return exec_cmd("CLUSTER", {"INFO"});
    }

    ResultType cluster_nodes()
    {
        return exec_cmd("CLUSTER", {"NODES"});
    }

    ResultType cluster_slots()
    {
        return exec_cmd("CLUSTER", {"SLOTS"});
    }

    ResultType eval_ro(std::string script, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(script));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("EVAL_RO", std::move(cmd_args));
    }

    ResultType evalsha_ro(std::string sha1, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(sha1));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("EVALSHA_RO", std::move(cmd_args));
    }

    ResultType fcall(std::string function_name, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(function_name));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("FCALL", std::move(cmd_args));
    }

    ResultType fcall_ro(std::string function_name, const std::vector<std::string> &keys, const std::vector<std::string> &args)
    {
        std::vector<std::string> cmd_args;
        cmd_args.reserve(2 + keys.size() + args.size());
        cmd_args.push_back(std::move(function_name));
        cmd_args.push_back(std::to_string(keys.size()));
        cmd_args.insert(cmd_args.end(), keys.begin(), keys.end());
        cmd_args.insert(cmd_args.end(), args.begin(), args.end());
        return exec_cmd("FCALL_RO", std::move(cmd_args));
    }

    ResultType function_load(std::string code, bool replace = false)
    {
        std::vector<std::string> args{"LOAD"};
        if (replace)
            args.push_back("REPLACE");
        args.push_back(std::move(code));
        return exec_cmd("FUNCTION", std::move(args));
    }

    ResultType function_list(std::string library_name = "", bool with_code = false)
    {
        std::vector<std::string> args{"LIST"};
        if (!library_name.empty()) {
            args.push_back("LIBRARYNAME");
            args.push_back(std::move(library_name));
        }
        if (with_code)
            args.push_back("WITHCODE");
        return exec_cmd("FUNCTION", std::move(args));
    }

    ResultType function_flush(bool async = false)
    {
        if (async)
            return exec_cmd("FUNCTION", {"FLUSH", "ASYNC"});
        return exec_cmd("FUNCTION", {"FLUSH"});
    }
};

} // namespace yuan::redis
