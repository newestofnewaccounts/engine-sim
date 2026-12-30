#ifndef ATG_ENGINE_SIM_SOUND_MAKER_H
#define ATG_ENGINE_SIM_SOUND_MAKER_H

#include "engine_builder.h"
#include "sound_studio.h"

#include <cstdint>
#include <string>
#include <vector>

class Engine;
class Simulator;
class Transmission;
class Vehicle;

// Light Edition: makes engine sounds without a window or graphics card.
// Shared by the light app, the Claude (MCP) server and the cloud checker.
namespace SoundMaker {
    struct LoadResult {
        Engine *engine = nullptr;
        Vehicle *vehicle = nullptr;
        Transmission *transmission = nullptr;
        std::string error;
    };

    struct Request {
        std::string enginePath;          // relative to assets; empty = use builder
        EngineBuilderSettings builder;
        SoundStudio::Mode mode = SoundStudio::Mode::Idle;
        double rpm = 3000.0;             // cruise, wide open and overrun only
        double load = 0.3;               // cruise only, 0..1
        double seconds = 4.0;
        std::string folder;
        std::string engineName;          // used in the file name
        std::string name;                // file name; empty = made from the settings
    };

    struct Result {
        std::string path;
        std::string error;               // empty when the sound was made
        double averageRpm = 0.0;
        double seconds = 0.0;
    };

    // Makes the assets folder next to the program the current folder and
    // switches file names to UTF-8. Call once at startup.
    bool enterAssetsFolder();
    std::string defaultFolder();         // Music\Engine Sounds

    LoadResult loadEngine(const std::string &assetsDir, const std::string &relativePath);
    Simulator *createSimulator(const LoadResult &loaded);
    void destroy(LoadResult *loaded, Simulator *simulator);

    // Cuts the audio to at least minLength samples so that its end runs
    // smoothly into its start. Needs loopPadding() extra samples.
    void makeLoop(std::vector<int16_t> *audio, size_t minLength);
    size_t loopPadding();

    // Writes a new seamless WAV; never overwrites an existing file.
    Result make(const std::string &assetsDir, const Request &request);
}

#endif /* ATG_ENGINE_SIM_SOUND_MAKER_H */
