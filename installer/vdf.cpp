#include "installer.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace nhoe {
namespace {

constexpr std::string_view variable = "WINEDLLOVERRIDES=";
constexpr std::string_view override_value = "dinput8=n,b";
constexpr std::string_view placeholder = "%command%";

bool space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

class Scanner {
public:
    explicit Scanner(std::string_view text) : text_(text) {
        if (text.substr(0, 3) == "\xef\xbb\xbf") {
            cursor_ = 3;
        }
    }

    std::vector<VdfEntry> scan(unsigned depth = 0) {
        if (depth > 64) {
            invalid();
        }
        std::vector<VdfEntry> entries;
        for (skip(); cursor_ < text_.size(); skip()) {
            if (text_[cursor_] == '}') {
                if (depth == 0) {
                    invalid();
                }
                return entries;
            }
            VdfEntry entry;
            entry.begin = cursor_;
            const bool key_quoted = text_[cursor_] == '"';
            entry.key = token();
            if (!key_quoted && (entry.key.empty() || entry.key.front() == '#')) {
                invalid();
            }
            skip();
            entry.value_begin = cursor_;
            entry.quoted = cursor_ < text_.size() && text_[cursor_] == '"';
            if (cursor_ < text_.size() && text_[cursor_] == '{') {
                entry.block = true;
                ++cursor_;
                entry.children = scan(depth + 1);
                entry.close = cursor_++;
            } else {
                entry.value = token();
            }
            entry.end = entry.value_end = cursor_;
            entries.push_back(std::move(entry));
        }
        if (depth != 0) {
            invalid();
        }
        return entries;
    }

private:
    [[noreturn]] static void invalid() {
        throw std::runtime_error("Invalid Steam configuration. Use Steam's Launch Options field to apply the change.");
    }

    void skip() {
        while (cursor_ < text_.size()) {
            if (space(text_[cursor_])) {
                ++cursor_;
            } else if (text_.substr(cursor_, 2) == "//") {
                const auto end = text_.find('\n', cursor_);
                cursor_ = end == text_.npos ? text_.size() : end + 1;
            } else {
                break;
            }
        }
    }

    std::string token() {
        if (cursor_ == text_.size() || text_[cursor_] == '{' || text_[cursor_] == '}' ||
            text_[cursor_] == '[') {
            invalid();
        }
        if (text_[cursor_] != '"') {
            const auto begin = cursor_;
            while (cursor_ < text_.size() && !space(text_[cursor_]) &&
                   text_[cursor_] != '{' && text_[cursor_] != '}' && text_[cursor_] != '"') {
                ++cursor_;
            }
            return std::string(text_.substr(begin, cursor_ - begin));
        }
        ++cursor_;
        std::string result;
        while (cursor_ < text_.size()) {
            const char next = text_[cursor_++];
            if (next == '"') {
                return result;
            }
            if (next == '\\' && cursor_ < text_.size() &&
                (text_[cursor_] == '"' || text_[cursor_] == '\\')) {
                result += text_[cursor_++];
            } else {
                result += next;
            }
        }
        invalid();
    }

    std::string_view text_;
    std::size_t cursor_ = 0;
};

const VdfEntry* app_entry(const std::vector<VdfEntry>& document, bool allow_absent = false) {
    const auto* current = &document;
    const VdfEntry* block = nullptr;
    for (const auto* key : {"UserLocalConfigStore", "Software", "Valve", "Steam", "apps", "359320"}) {
        block = vdf_child(*current, key);
        if (!block && allow_absent) {
            return nullptr;
        }
        if (!block || !block->block) {
            throw std::runtime_error("This Steam account has no Elite Dangerous entry. Use Steam's Launch Options field.");
        }
        current = &block->children;
    }
    return block;
}

struct Word {
    std::string value;
    std::size_t begin, end;
    bool literal = true;
};

[[noreturn]] void unsupported_options() {
    throw std::runtime_error("These Launch Options need a manual edit. Keep your existing command and add the mod options.");
}

std::vector<Word> shell_words(std::string_view input) {
    std::vector<Word> words;
    std::size_t position = 0;
    while (position < input.size()) {
        if (input[position] == ' ' || input[position] == '\t') {
            ++position;
            continue;
        }
        Word word{{}, position, 0, true};
        char quote = 0;
        while (position < input.size()) {
            const char c = input[position++];
            if (c == '\r' || c == '\n' || c == '\0') {
                unsupported_options();
            }
            if (!quote && (c == ' ' || c == '\t')) {
                --position;
                break;
            }
            if (c == quote) {
                quote = 0;
                continue;
            }
            if (!quote && (c == '\'' || c == '"')) {
                quote = c;
                continue;
            }
            if (c == '\\' && quote != '\'') {
                if (position == input.size() || input[position] == '\n' || input[position] == '\r') {
                    unsupported_options();
                }
                if (!quote || std::string_view("\"\\$`").find(input[position]) != input.npos) {
                    word.value += input[position++];
                    continue;
                }
            }
            if (!quote && std::string_view(";&|<>()#`").find(c) != input.npos) {
                unsupported_options();
            }
            if (quote != '\'' && (c == '$' || c == '`')) {
                word.literal = false;
            }
            word.value += c;
        }
        if (quote) {
            unsupported_options();
        }
        word.end = position;
        words.push_back(std::move(word));
    }
    return words;
}

std::string quote_shell(std::string_view value) {
    if (value.find_first_of("\r\n%") != value.npos || value.find('\0') != value.npos) {
        throw std::runtime_error("This folder name needs manual Steam setup.");
    }
    std::string result = "'";
    for (char c : value) {
        result += c == '\'' ? "'\\''" : std::string(1, c);
    }
    return result + "'";
}

std::string quote_vdf(std::string_view value) {
    std::string result;
    for (const auto c : value) {
        if (c == '\\' || c == '"') {
            result += '\\';
        }
        result += c;
    }
    return result;
}

std::vector<std::string> split_overrides(std::string_view value) {
    std::vector<std::string> overrides;
    for (;;) {
        const auto separator = value.find(';');
        overrides.emplace_back(value.substr(0, separator));
        if (separator == value.npos) {
            return overrides;
        }
        value.remove_prefix(separator + 1);
    }
}

bool dinput_entry(const std::string& value) {
    const std::string_view text(value);
    const auto names = lower(std::string(text.substr(0, text.find('='))));
    std::size_t offset = 0;
    while (offset <= names.size()) {
        const auto end = names.find(',', offset);
        auto name = names.substr(offset, end == names.npos ? end : end - offset);
        name.erase(0, name.find_first_not_of(" \t"));
        if (!name.empty()) {
            name.erase(name.find_last_not_of(" \t") + 1);
        }
        if (name == "dinput8" || name == "dinput8.dll" || name == "*dinput8" || name == "*dinput8.dll") {
            return true;
        }
        if (end == names.npos) {
            break;
        }
        offset = end + 1;
    }
    return false;
}

struct LaunchTokens {
    std::vector<Word> words;
    std::optional<std::size_t> command, overrides;
};

LaunchTokens tokenize(std::string_view input) {
    LaunchTokens result{shell_words(input), {}, {}};
    bool prefix = true;
    for (std::size_t i = 0; i < result.words.size(); ++i) {
        const auto& word = result.words[i];
        const auto raw = input.substr(word.begin, word.end - word.begin);
        if (raw == placeholder) {
            if (result.command) {
                unsupported_options();
            }
            result.command = i;
        } else if (raw.find(placeholder) != raw.npos) {
            unsupported_options();
        }
        if (word.value.compare(0, variable.size(), variable) == 0) {
            if (result.overrides || !prefix || raw.substr(0, variable.size()) != variable || !word.literal) {
                unsupported_options();
            }
            result.overrides = i;
        }
        const auto equal = raw.find('=');
        if (equal == raw.npos || equal == 0 ||
            raw.substr(0, equal).find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") != raw.npos) {
            prefix = false;
        }
    }
    return result;
}

std::string wrapper_path(const fs::path& game) {
    return utf8(game / "ed-vr-haptics/launch-with-vr.sh");
}

std::optional<std::size_t> wrapper_index(const LaunchTokens& tokens, std::string_view path) {
    if (!tokens.command) {
        return {};
    }
    std::optional<std::size_t> result;
    for (std::size_t i = 0; i + 1 < *tokens.command; ++i) {
        const auto& program = tokens.words[i];
        const auto& script = tokens.words[i + 1];
        if (program.literal && program.value == "bash" && script.literal && script.value == path) {
            if (result) {
                unsupported_options();
            }
            result = i;
        }
    }
    return result;
}

std::string without_wrapper(std::string_view input, const LaunchTokens& tokens, std::size_t index) {
    auto result = std::string(input);
    const auto begin = tokens.words[index].begin;
    const auto end = tokens.words[index + 2].begin;
    result.erase(begin, end - begin);
    return result;
}

std::string remove_added(std::string_view current, std::string_view before, std::string_view after,
                         std::string_view path) {
    auto result = std::string(current);
    const auto old_tokens = tokenize(before);
    const auto new_tokens = tokenize(after);
    auto current_tokens = tokenize(result);
    if (!wrapper_index(old_tokens, path) && wrapper_index(new_tokens, path)) {
        if (const auto wrapper = wrapper_index(current_tokens, path)) {
            result = without_wrapper(result, current_tokens, *wrapper);
            current_tokens = tokenize(result);
        } else if (std::any_of(current_tokens.words.begin(), current_tokens.words.end(), [&](const Word& word) {
            return word.value == path;
        })) {
            throw std::runtime_error("Remove the modified EDUP-NHOE launch wrapper in Steam before uninstalling.");
        }
    }

    const auto contains_added_override = [](const LaunchTokens& tokens) {
        if (!tokens.overrides) {
            return false;
        }
        const auto& word = tokens.words[*tokens.overrides];
        const auto values = split_overrides(std::string_view(word.value).substr(variable.size()));
        return std::count(values.begin(), values.end(), override_value) == 1;
    };
    if (!contains_added_override(old_tokens) && contains_added_override(new_tokens) &&
        contains_added_override(current_tokens)) {
        const auto& word = current_tokens.words[*current_tokens.overrides];
        auto values = split_overrides(std::string_view(word.value).substr(variable.size()));
        values.erase(std::find(values.begin(), values.end(), override_value));
        if (values.empty()) {
            if (old_tokens.overrides &&
                old_tokens.words[*old_tokens.overrides].value.size() == variable.size()) {
                const auto& original = old_tokens.words[*old_tokens.overrides];
                result.replace(word.begin, word.end - word.begin,
                               before.substr(original.begin, original.end - original.begin));
            } else {
                result.erase(word.begin, word.end - word.begin);
                if (word.begin < result.size() && result[word.begin] == ' ') {
                    result.erase(word.begin, 1);
                }
            }
        } else {
            std::string joined = values.front();
            for (std::size_t i = 1; i < values.size(); ++i) {
                joined += ";" + values[i];
            }
            result.replace(word.begin, word.end - word.begin, std::string(variable) + quote_shell(joined));
        }
    }
    if (!old_tokens.command && new_tokens.command) {
        const auto remaining = tokenize(result);
        if (remaining.command == 0 &&
            std::all_of(remaining.words.begin() + 1, remaining.words.end(), [](const Word& word) {
                return !word.value.empty() && (word.value.front() == '/' || word.value.front() == '-');
            })) {
            const auto& command = remaining.words.front();
            const auto spacer = command.end < result.size() && result[command.end] == ' ' ? 1 : 0;
            result.erase(command.begin, command.end - command.begin + spacer);
        }
    }
    return result;
}

std::size_t line_start(std::string_view document, std::size_t offset) {
    if (offset == 0) {
        return 0;
    }
    const auto end = document.rfind('\n', offset - 1);
    return end == document.npos ? 0 : end + 1;
}

bool indentation_only(std::string_view value) {
    return value.find_first_not_of(" \t") == value.npos;
}

std::string set_value(std::string_view document, const VdfEntry& app, const VdfEntry* value,
                      std::string_view updated) {
    std::string result(document);
    if (value) {
        if (!value->quoted || value->block) {
            unsupported_options();
        }
        result.replace(value->value_begin + 1, value->value_end - value->value_begin - 2, quote_vdf(updated));
    } else {
        const auto line = line_start(document, app.close);
        const auto indent = document.substr(line, app.close - line);
        const auto eol = document.find("\r\n") == document.npos ? "\n" : "\r\n";
        if (!indentation_only(indent)) {
            result.insert(app.close, "\"LaunchOptions\" \"" + quote_vdf(updated) + "\" ");
        } else {
            std::string item_indent = std::string(indent) + "\t";
            if (!app.children.empty()) {
                const auto first = app.children.front().begin;
                const auto sibling = document.substr(line_start(document, first), first - line_start(document, first));
                if (indentation_only(sibling) && sibling.size() > indent.size()) {
                    item_indent = sibling;
                }
            }
            result.insert(line, item_indent + "\"LaunchOptions\"\t\"" + quote_vdf(updated) + "\"" + eol);
        }
    }
    const auto patched = parse_vdf(result);
    const auto* reread = vdf_child(app_entry(patched)->children, "LaunchOptions");
    if (!reread || reread->value != updated) {
        throw std::runtime_error("Steam Launch Options could not be verified after editing.");
    }
    return result;
}

} // namespace

std::vector<VdfEntry> parse_vdf(std::string_view text) {
    return Scanner(text).scan();
}

const VdfEntry* vdf_child(const std::vector<VdfEntry>& entries, std::string_view key) {
    const auto requested = lower(std::string(key));
    const VdfEntry* match = nullptr;
    for (const auto& entry : entries) {
        if (lower(entry.key) != requested) {
            continue;
        }
        if (match) {
            throw std::runtime_error("Steam configuration contains duplicate " + std::string(key) + " entries.");
        }
        match = &entry;
    }
    return match;
}

std::string launch_options(std::string_view current, const fs::path& game, bool vr) {
    auto result = std::string(current);
    auto tokens = tokenize(result);
    if (!tokens.command) {
        if (!tokens.words.empty() && !std::all_of(tokens.words.begin(), tokens.words.end(), [](const Word& word) {
            return !word.value.empty() && (word.value.front() == '/' || word.value.front() == '-');
        })) {
            unsupported_options();
        }
        result = std::string(placeholder) + (result.empty() ? "" : " " + result);
        tokens = tokenize(result);
    }
    const auto path = wrapper_path(game);
    if (vr && !wrapper_index(tokens, path)) {
        result.insert(tokens.words[*tokens.command].begin, "bash " + quote_shell(path) + " ");
    }
    if (tokens.overrides) {
        const auto& word = tokens.words[*tokens.overrides];
        const auto values = split_overrides(std::string_view(word.value).substr(variable.size()));
        const auto count = std::count_if(values.begin(), values.end(), dinput_entry);
        if (count != 0) {
            if (count != 1 || std::find(values.begin(), values.end(), override_value) == values.end()) {
                throw std::runtime_error("Steam already has a different dinput8 override. Update it manually.");
            }
        } else {
            const auto previous = std::string_view(word.value).substr(variable.size());
            const auto combined = (previous.empty() ? "" : std::string(previous) + ";") + std::string(override_value);
            result.replace(word.begin, word.end - word.begin, std::string(variable) + quote_shell(combined));
        }
    } else {
        result.insert(0, "WINEDLLOVERRIDES=\"dinput8=n,b\" ");
    }
    return result;
}

LaunchEdit steam_edit(std::string_view document, const fs::path& game, bool vr, const std::optional<Json>& prior) {
    const auto entries = parse_vdf(document);
    const auto& app = *app_entry(entries);
    const auto* value = vdf_child(app.children, "LaunchOptions");
    if (value && (value->block || !value->quoted)) {
        unsupported_options();
    }

    LaunchEdit edit;
    edit.before = value ? value->value : std::string{};
    edit.added_value = !value;
    edit.vr = vr;
    edit.before_document = document;
    auto baseline = edit.before;
    if (prior && value) {
        const auto before = prior->at("before").get<std::string>();
        const auto after = prior->at("after").get<std::string>();
        baseline = baseline == after ? before : remove_added(baseline, before, after, wrapper_path(game));
    }
    edit.baseline = baseline;
    edit.after = launch_options(baseline, game, vr);
    edit.after_document = edit.before == edit.after ? edit.before_document :
                          set_value(document, app, value, edit.after);
    return edit;
}

std::optional<std::string> steam_option_value(std::string_view document) {
    const auto entries = parse_vdf(document);
    const auto* app = app_entry(entries, true);
    const auto* value = app ? vdf_child(app->children, "LaunchOptions") : nullptr;
    if (!value) {
        return {};
    }
    if (value->block || !value->quoted) {
        unsupported_options();
    }
    return value->value;
}

std::string steam_undo(std::string_view document, const Json& receipt) {
    const auto entries = parse_vdf(document);
    const auto* app = app_entry(entries, true);
    const auto* value = app ? vdf_child(app->children, "LaunchOptions") : nullptr;
    if (!value) {
        return std::string(document);
    }
    if (value->block || !value->quoted) {
        unsupported_options();
    }

    const auto before = receipt.at("before").get<std::string>();
    const auto after = receipt.at("after").get<std::string>();
    if (value->value == after && receipt.at("added_value").get<bool>()) {
        auto result = std::string(document);
        const auto line = line_start(document, value->begin);
        const auto end = document.find('\n', value->end);
        if (end != document.npos && indentation_only(document.substr(line, value->begin - line)) &&
            document.substr(value->end, end - value->end).find_first_not_of(" \t\r") == document.npos) {
            result.erase(line, end + 1 - line);
        } else {
            const auto span = value->end - value->begin;
            const auto space_after = value->end < document.size() && document[value->end] == ' ' ? 1 : 0;
            result.erase(value->begin, span + space_after);
        }
        parse_vdf(result);
        return result;
    }

    const auto next = value->value == after ? before :
        remove_added(value->value, before, after, receipt.at("wrapper").get<std::string>());
    return next == value->value ? std::string(document) : set_value(document, *app, value, next);
}

} // namespace nhoe
