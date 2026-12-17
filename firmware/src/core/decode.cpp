#include "receiver.h"
#include <rapidjson/reader.h>
#include <rapidjson/memorystream.h>
#include <cstring>
#include <cctype>

namespace tokn {
namespace {
// SAX keeps untrusted JSON off the task stack and rejects duplicates before
// they could overwrite a field. The only legal nesting is root -> array -> row.
enum Group { Root, Sessions, Quotas, Balances };
enum Field {
    Version,
    Boot,
    Origin,
    Seq,
    Sent,
    SessionList,
    QuotaList,
    BalanceList,
    Id,
    Tool,
    Model,
    State,
    Tokens,
    Provider,
    Account,
    Observed,
    Window,
    Used,
    Reset,
    Available,
    None
};
const char *const names[] = {
    "v",        "boot_id",     "source",   "seq",      "sent_at",  "sessions",         "quotas",
    "balances", "id",          "tool",     "model",    "state",    "tokens",           "provider",
    "account",  "observed_at", "window_s", "used_pct", "reset_at", "available_kopecks"};
constexpr unsigned bit(Field f) { return 1u << f; }
constexpr unsigned common = bit(Provider) | bit(Account) | bit(Observed);
constexpr unsigned required[] = {bit(Id) - 1, bit(Provider) - bit(Id),
                                 common | bit(Window) | bit(Used) | bit(Reset),
                                 common | bit(Available)};

struct Parser : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, Parser> {
    Snapshot &out;
    Source &source;
    char *boot;
    uint64_t sent = 0;
    unsigned root = 0, row = 0;
    Group group = Root;
    Field field = None;
    bool started = false, inRow = false, complete = false;
    Session *session = nullptr;
    Quota *quota = nullptr;
    Balance *balance = nullptr;
    Reading *reading = nullptr;

    Parser(Snapshot &s, Source &src, char *id) : out(s), source(src), boot(id) {}
    bool Default() { return false; }
    bool StartObject() {
        if (!started)
            return started = true;
        if (group == Root || inRow)
            return false;
        row = 0;
        inRow = true;
        if (group == Sessions && !out.sessions.full())
            session = &out.sessions.append();
        else if (group == Quotas && !out.quotas.full())
            reading = quota = &out.quotas.append();
        else if (group == Balances && !out.balances.full())
            reading = balance = &out.balances.append();
        else
            return false;
        return true;
    }
    bool EndObject(unsigned) {
        if (group == Root)
            return complete = (root == required[Root]);
        inRow = false;
        return row == required[group];
    }
    bool Key(const char *s, unsigned n, bool) {
        if (strlen(s) != n)
            return false;
        unsigned &seen = group == Root ? root : row;
        for (int i = 0; i < None; ++i) {
            if (strcmp(s, names[i]))
                continue;
            field = Field(i);
            if (!(required[group] & bit(field)) || (seen & bit(field)))
                return false;
            seen |= bit(field);
            return true;
        }
        return false;
    }
    bool StartArray() {
        if (group != Root || field < SessionList || field > BalanceList)
            return false;
        group = Group(field - SessionList + 1);
        field = None;
        return true;
    }
    bool EndArray(unsigned) {
        group = Root;
        field = None;
        return true;
    }
    bool scalar() const { return inRow || (group == Root && started); }
    bool String(const char *s, unsigned n, bool) {
        if (!scalar() || !n || n > 48 || strlen(s) != n)
            return false;
        for (unsigned i = 0; i < n; ++i) {
            const unsigned char c = s[i];
            if (c < 32 || c == 127 || c == '/' || c == '\\' ||
                (c == 0xc2 && uint8_t(s[i + 1]) <= 0xa0))
                return false;
        }
        switch (field) {
        case Boot:
            if (n != 32 || strspn(s, "0123456789abcdefABCDEF") != 32)
                return false;
            strcpy(boot, s);
            break;
        case Origin:
            source = !strcmp(s, "desktop") ? Desktop : !strcmp(s, "laptop") ? Laptop : Unknown;
            break;
        case Id:
            for (const auto &other : out.sessions)
                if (!strcmp(other.id, s))
                    return false;
            strcpy(session->id, s);
            break;
        case Model:
            strcpy(session->model, s);
            break;
        case Tool:
            if (strcmp(s, "codex") && strcmp(s, "opencode"))
                return false;
            strcpy(session->tool, s);
            break;
        case State:
            if (strcmp(s, "running") && strcmp(s, "permission") && strcmp(s, "idle") &&
                strcmp(s, "error"))
                return false;
            strcpy(session->state, s);
            break;
        case Provider:
            strcpy(reading->provider, s);
            break;
        case Account:
            strcpy(reading->account, s);
            break;
        default:
            return false;
        }
        return true;
    }
    bool Null() { return inRow && field == Tokens; }
    bool Double(double x) {
        if (!inRow || field != Used || !(x >= 0 && x <= 100))
            return false;
        quota->remaining = 100 - x;
        return true;
    }
    bool Int(int x) { return Int64(x); }
    bool Int64(int64_t x) {
        if (x >= 0)
            return Uint64(x);
        if (!inRow || field != Available)
            return false;
        balance->kopecks = x;
        return true;
    }
    bool Uint(unsigned x) { return Uint64(x); }
    bool Uint64(uint64_t x) {
        if (!scalar())
            return false;
        switch (field) {
        case Version:
            return x == 1;
        case Seq:
            out.seq = x;
            return x > 0;
        case Sent:
            sent = x;
            break;
        case Tokens:
            session->tokens = x;
            session->hasTokens = true;
            break;
        case Observed:
            reading->observed = x;
            break;
        case Window:
            quota->window = x;
            return x > 0;
        case Used:
            return Double(x);
        case Reset:
            quota->reset = x;
            break;
        case Available:
            if (x > INT64_MAX)
                return false;
            balance->kopecks = x;
            break;
        default:
            return false;
        }
        return true;
    }
};
} // namespace

bool decode(const char *body, size_t size, Snapshot &out, Source &source, char *boot) {
    if (!body || memchr(body, 0, size))
        return false;
    rapidjson::MemoryStream input(body, size);
    rapidjson::Reader reader;
    Parser parser(out, source, boot);
    if (!reader.Parse<rapidjson::kParseValidateEncodingFlag>(input, parser) || !parser.complete)
        return false;
    for (auto &q : out.quotas)
        if (q.observed > parser.sent)
            return false;
    for (auto &b : out.balances)
        if (b.observed > parser.sent)
            return false;
    return true;
}
} // namespace tokn
