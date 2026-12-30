// Light Edition: lets Claude make engine sounds.
//
// A Model Context Protocol server: one JSON-RPC message per line on stdin and
// stdout. Speaks both the current protocol (2026-07-28, no handshake) and the
// older ones that start with "initialize".

#include "../include/engine_library.h"
#include "../include/sound_maker.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <io.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using json = nlohmann::json;
using Builder = EngineBuilderSettings;
using Mode = SoundStudio::Mode;

namespace {
    const char *AssetsDir = "../assets";
    const char *CurrentProtocol = "2026-07-28";
    const std::vector<std::string> OlderProtocols = { "2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05" };
    const char *Instructions =
        "Makes realistic engine sounds as seamless looping WAV files (16-bit, 44.1 kHz, mono) for games. "
        "For a racing game, make a set of loops for one engine: idle, plus cruise or wide_open and overrun "
        "at several rpm values, then crossfade and pitch-shift between them by rpm.";

    // Same order as SoundStudio::Mode, without Off
    const std::vector<std::string> Sounds = { "idle", "cruise", "wide_open", "overrun", "redline", "rev_limiter" };
    const std::vector<std::string> Layouts = { "inline", "v", "flat" };
    const std::vector<std::string> Characters = { "torquey", "balanced", "rev_happy" };
    const std::vector<std::string> Cams = { "mild", "sport", "race" };
    const std::vector<std::string> Exhausts = { "quiet", "sporty", "loud" };

    int choice(const std::vector<std::string> &options, const json &value, const char *what) {
        const auto it = std::find(options.begin(), options.end(), value.get<std::string>());
        if (it == options.end()) {
            throw std::runtime_error("Unknown " + std::string(what) + ". Use one of: " + json(options).dump());
        }

        return (int)(it - options.begin());
    }

    json toolList() {
        json engines = json::array();
        for (const EngineEntry &entry : EngineLibrary::scan(AssetsDir)) engines.push_back(entry.name);

        return json::array({ {
            { "name", "make_engine_sound" },
            { "title", "Make engine sound" },
            { "description",
                "Simulates an engine and saves one seamless looping WAV file. Returns the file path. "
                "Give either engine or custom_engine. Never overwrites files. Can take up to a minute." },
            { "inputSchema", {
                { "type", "object" },
                { "additionalProperties", false },
                { "required", json::array({ "sound" }) },
                { "properties", {
                    { "engine", { { "type", "string" }, { "enum", engines }, { "description", "A built-in engine" } } },
                    { "custom_engine", {
                        { "type", "object" },
                        { "additionalProperties", false },
                        { "description", "Design an engine instead of using a built-in one" },
                        { "properties", {
                            { "layout", { { "enum", Layouts }, { "default", "v" } } },
                            { "cylinders", { { "type", "integer" }, { "default", 8 },
                                { "description", "inline: 1-6 or 8, v: 6/8/10/12, flat: 2/4/6. Others use the closest." } } },
                            { "liters", { { "type", "number" }, { "default", 5.0 }, { "description", "0.1 to 1.1 per cylinder, at most 9" } } },
                            { "redline_rpm", { { "type", "integer" }, { "minimum", 3000 }, { "maximum", 12000 }, { "default", 6500 } } },
                            { "character", { { "enum", Characters }, { "default", "balanced" } } },
                            { "cam", { { "enum", Cams }, { "default", "sport" }, { "description", "race gives a lumpy idle" } } },
                            { "exhaust", { { "enum", Exhausts }, { "default", "sporty" } } }
                        } }
                    } },
                    { "sound", { { "type", "string" }, { "enum", Sounds }, { "description",
                        "idle: no throttle; cruise: held at rpm with part throttle; wide_open: held at rpm with full throttle; "
                        "overrun: held at rpm with the throttle closed (lift-off); redline: full throttle at the redline; "
                        "rev_limiter: bouncing off the limiter" } } },
                    { "rpm", { { "type", "number" }, { "minimum", 600 }, { "default", 3000 },
                        { "description", "For cruise, wide_open and overrun. Limited to the engine's redline." } } },
                    { "load", { { "type", "number" }, { "minimum", 0 }, { "maximum", 1 }, { "default", 0.3 },
                        { "description", "Throttle for cruise" } } },
                    { "seconds", { { "type", "number" }, { "minimum", 1 }, { "maximum", 30 }, { "default", 4 },
                        { "description", "Minimum length; up to 0.4 s is added to make the loop seamless" } } },
                    { "folder", { { "type", "string" }, { "description",
                        "Absolute folder to save in, such as the game's sound folder. Default: Music\\Engine Sounds" } } },
                    { "file_name", { { "type", "string" }, { "description", "Without .wav" } } }
                } }
            } },
            { "annotations", { { "readOnlyHint", false }, { "destructiveHint", false }, { "openWorldHint", false } } }
        } });
    }

    double number(const json &args, const char *key, double fallback, double lo, double hi) {
        const double value = args.value(key, fallback);
        if (!(value >= lo && value <= hi)) {
            throw std::runtime_error(std::string(key) + " must be from " + json(lo).dump() + " to " + json(hi).dump());
        }

        return value;
    }

    std::string makeEngineSound(const json &args) {
        if (args.contains("engine") == args.contains("custom_engine")) {
            throw std::runtime_error("Give either engine or custom_engine");
        }

        SoundMaker::Request request;
        std::string engineName;
        if (args.contains("engine")) {
            engineName = args.at("engine").get<std::string>();
            for (const EngineEntry &entry : EngineLibrary::scan(AssetsDir)) {
                if (entry.name == engineName) request.enginePath = entry.relativePath;
            }
            if (request.enginePath.empty()) {
                throw std::runtime_error("Unknown engine. The tool's input schema lists the engine names.");
            }
        }
        else {
            const json &c = args.at("custom_engine");
            Builder &b = request.builder;
            b.layout = (Builder::Layout)choice(Layouts, c.value("layout", json("v")), "layout");
            b.cylinders = (int)number(c, "cylinders", 8, 1, 12);
            b.displacementLiters = number(c, "liters", 5.0, 0.1, 9.0);
            b.redlineRpm = (int)number(c, "redline_rpm", 6500, 3000, 12000);
            b.character = (Builder::Character)choice(Characters, c.value("character", json("balanced")), "character");
            b.cam = (Builder::Cam)choice(Cams, c.value("cam", json("sport")), "cam");
            b.exhaust = (Builder::Exhaust)choice(Exhausts, c.value("exhaust", json("sporty")), "exhaust");
            EngineBuilder::sanitize(&b);
            engineName = EngineBuilder::engineName(b);
        }

        request.mode = (Mode)(1 + choice(Sounds, args.at("sound"), "sound"));
        request.rpm = number(args, "rpm", 3000, 600, 30000);
        request.load = number(args, "load", 0.3, 0, 1);
        request.seconds = number(args, "seconds", 4, 1, 30);

        request.folder = args.value("folder", SoundMaker::defaultFolder());
        if (!std::filesystem::path(request.folder).is_absolute()) {
            throw std::runtime_error("folder must be an absolute path");
        }

        request.engineName = engineName;
        request.name = args.value("file_name", "");

        const SoundMaker::Result result = SoundMaker::make(AssetsDir, request);
        if (!result.error.empty()) throw std::runtime_error(result.error);

        return json({
            { "path", result.path },
            { "engine", engineName },
            { "average_rpm", std::round(result.averageRpm) },
            { "seconds", std::round(result.seconds * 100) / 100 }
        }).dump(2);
    }

    json callTool(const json &args) {
        std::string text;
        bool failed = false;
        try {
            text = makeEngineSound(args);
        }
        catch (const std::exception &e) {
            text = e.what();
            failed = true;
        }

        return {
            { "content", json::array({ { { "type", "text" }, { "text", text } } }) },
            { "isError", failed }
        };
    }

    json error(const json &id, int code, const std::string &message, const json &data = nullptr) {
        json e = { { "code", code }, { "message", message } };
        if (!data.is_null()) e["data"] = data;
        return { { "jsonrpc", "2.0" }, { "id", id }, { "error", e } };
    }

    // Returns null when no reply is needed
    json handle(const json &message) {
        if (!message.is_object() || !message.contains("method") || !message["method"].is_string()) {
            return error(nullptr, -32600, "Invalid request");
        }
        if (!message.contains("id")) return nullptr; // a notification

        const json &id = message["id"];
        const std::string method = message["method"];
        const json params = message.value("params", json::object());
        const json serverInfo = { { "name", "engine-sounds" }, { "version", "1.0.0" } };

        std::string protocol;
        if (params.contains("_meta")) {
            protocol = params["_meta"].value("io.modelcontextprotocol/protocolVersion", "");
        }
        const bool current = !protocol.empty();
        if (current && protocol != CurrentProtocol) {
            return error(id, -32022, "Unsupported protocol version",
                { { "supported", json::array({ CurrentProtocol }) }, { "requested", protocol } });
        }

        json result;
        if (method == "initialize") {
            const std::string asked = params.value("protocolVersion", "");
            const bool known = std::find(OlderProtocols.begin(), OlderProtocols.end(), asked) != OlderProtocols.end();
            result = {
                { "protocolVersion", known ? asked : OlderProtocols[0] },
                { "capabilities", { { "tools", json::object() } } },
                { "serverInfo", serverInfo },
                { "instructions", Instructions }
            };
        }
        else if (method == "server/discover") {
            result = {
                { "supportedVersions", json::array({ CurrentProtocol }) },
                { "capabilities", { { "tools", json::object() } } },
                { "_meta", { { "io.modelcontextprotocol/serverInfo", serverInfo } } },
                { "instructions", Instructions }
            };
        }
        else if (method == "ping") {
            result = json::object();
        }
        else if (method == "tools/list") {
            result = { { "tools", toolList() } };
        }
        else if (method == "tools/call") {
            if (params.value("name", "") != "make_engine_sound") return error(id, -32602, "Unknown tool");
            result = callTool(params.value("arguments", json::object()));
        }
        else {
            return error(id, -32601, "Method not found");
        }

        if (current) {
            result["resultType"] = "complete";
            if (method == "server/discover" || method == "tools/list") {
                result["ttlMs"] = 60000;
                result["cacheScope"] = "private";
            }
        }

        return { { "jsonrpc", "2.0" }, { "id", id }, { "result", result } };
    }
}

int main() {
    _setmode(_fileno(stdout), _O_BINARY); // plain \n line ends

    if (!SoundMaker::enterAssetsFolder()) {
        std::cerr << "The assets folder is missing next to this program" << std::endl;
        return 1;
    }

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;

        json reply;
        const json message = json::parse(line, nullptr, false);
        if (message.is_discarded()) {
            reply = error(nullptr, -32700, "Parse error");
        }
        else {
            try {
                reply = handle(message);
            }
            catch (const json::exception &e) {
                reply = error(message.value("id", json()), -32602, e.what());
            }
        }

        if (!reply.is_null()) {
            std::cout << reply.dump(-1, ' ', false, json::error_handler_t::replace) << std::endl;
        }
    }

    return 0;
}
