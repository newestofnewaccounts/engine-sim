#include "../include/sound_maker.h"

#include "../include/delta.h"
#include "../include/engine.h"
#include "../include/engine_library.h"
#include "../include/exhaust_system.h"
#include "../include/impulse_response.h"
#include "../include/simulator.h"
#include "../include/transmission.h"
#include "../include/vehicle.h"
#include "../include/wav_recorder.h"

#include "../scripting/include/compiler.h"

#include <Windows.h>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <filesystem>

#undef min
#undef max

namespace fs = std::filesystem;

namespace {
    constexpr int SampleRate = 44100;
    constexpr size_t FadeSamples = SampleRate / 10;
    // Two full cycles at 600 rpm, the slowest speed that can be asked for
    constexpr size_t LoopSearch = SampleRate * 4 / 10;
}

bool SoundMaker::enterAssetsFolder() {
    std::setlocale(LC_CTYPE, ".UTF8");

    wchar_t exe[MAX_PATH] = { 0 };
    const DWORD length = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (length == 0 || length == MAX_PATH) return false;

    std::error_code ec;
    fs::current_path(fs::path(exe).parent_path() / "assets", ec);
    return !ec;
}

std::string SoundMaker::defaultFolder() {
    const wchar_t *home = _wgetenv(L"USERPROFILE");
    return (home != nullptr)
        ? (fs::path(home) / "Music" / "Engine Sounds").string()
        : fs::absolute("../sounds").string();
}

SoundMaker::LoadResult SoundMaker::loadEngine(const std::string &assetsDir, const std::string &relativePath) {
    LoadResult result;

    const std::string session = EngineLibrary::writeSessionScript(
        assetsDir, relativePath, EngineLibrary::DefaultTheme, &result.error);
    if (session.empty()) return result;

    // The compiler keeps its output between runs
    *es_script::Compiler::output() = es_script::Compiler::Output();

    es_script::Compiler compiler;
    compiler.initialize((fs::path(assetsDir) / ".." / "es").string() + "/");
    const bool compiled = compiler.compile(session.c_str());
    if (compiled) {
        const es_script::Compiler::Output output = compiler.execute();
        result.engine = output.engine;
        result.vehicle = output.vehicle;
        result.transmission = output.transmission;
    }
    compiler.destroy();

    if (!compiled) {
        result.error = EngineLibrary::summarizeErrorLog("error_log.log");
    }
    else if (result.engine == nullptr || result.vehicle == nullptr || result.transmission == nullptr) {
        result.error = "The script ran but did not create an engine, vehicle and transmission";
    }

    return result;
}

Simulator *SoundMaker::createSimulator(const LoadResult &loaded) {
    Engine *engine = loaded.engine;
    Simulator *simulator = engine->createSimulator(loaded.vehicle, loaded.transmission);
    engine->calculateDisplacement();
    simulator->setSimulationFrequency((int)engine->getSimulationFrequency());

    Synthesizer::AudioParameters audio = simulator->synthesizer().getAudioParameters();
    audio.inputSampleNoise = static_cast<float>(engine->getInitialJitter());
    audio.airNoise = static_cast<float>(engine->getInitialNoise());
    audio.dF_F_mix = static_cast<float>(engine->getInitialHighFrequencyGain());
    simulator->synthesizer().setAudioParameters(audio);

    for (int i = 0; i < engine->getExhaustSystemCount(); ++i) {
        ImpulseResponse *response = engine->getExhaustSystem(i)->getImpulseResponse();

        ysWindowsAudioWaveFile waveFile;
        waveFile.OpenFile(response->getFilename().c_str());
        waveFile.InitializeInternalBuffer(waveFile.GetSampleCount());
        waveFile.FillBuffer(0);
        waveFile.CloseFile();

        simulator->synthesizer().initializeImpulseResponse(
            reinterpret_cast<const int16_t *>(waveFile.GetBuffer()),
            waveFile.GetSampleCount(),
            response->getVolume(),
            i
        );

        waveFile.DestroyInternalBuffer();
    }

    return simulator;
}

void SoundMaker::destroy(LoadResult *loaded, Simulator *simulator) {
    if (simulator != nullptr) {
        simulator->releaseSimulation();
        delete simulator;
    }

    delete loaded->vehicle;
    delete loaded->transmission;
    if (loaded->engine != nullptr) {
        loaded->engine->destroy();
        delete loaded->engine;
    }

    *loaded = LoadResult();
}

size_t SoundMaker::loopPadding() {
    return LoopSearch + FadeSamples;
}

void SoundMaker::makeLoop(std::vector<int16_t> *audio, size_t minLength) {
    std::vector<int16_t> &x = *audio;

    // Find the cut where the engine is at the same point of its cycle as at
    // the start, so the crossfade blends two matching waves.
    size_t best = minLength;
    double bestError = -1;
    for (size_t cut = minLength; cut < minLength + LoopSearch; ++cut) {
        double error = 0;
        for (size_t i = 0; i < FadeSamples; i += 4) {
            const double d = (double)x[cut + i] - x[i];
            error += d * d;
        }

        if (bestError < 0 || error < bestError) {
            bestError = error;
            best = cut;
        }
    }

    for (size_t i = 0; i < FadeSamples; ++i) {
        const double f = (double)i / FadeSamples;
        x[i] = (int16_t)std::lround(x[i] * f + x[best + i] * (1 - f));
    }

    x.resize(best);
}

SoundMaker::Result SoundMaker::make(const std::string &assetsDir, const Request &request) {
    Result result;

    // 1. Load the engine
    LoadResult loaded;
    if (request.enginePath.empty()) {
        const std::string path = EngineLibrary::saveCustomEngine(
            assetsDir, "sound_maker_temp", EngineBuilder::generateScript(request.builder), &result.error);
        if (path.empty()) return result;

        loaded = loadEngine(assetsDir, path);
        std::error_code ec;
        fs::remove(fs::path(assetsDir) / path, ec);
    }
    else {
        loaded = loadEngine(assetsDir, request.enginePath);
    }

    if (!loaded.error.empty()) {
        result.error = loaded.error;
        destroy(&loaded, nullptr);
        return result;
    }

    Engine *engine = loaded.engine;
    Simulator *simulator = createSimulator(loaded);

    // 2. Run it. The audio is rendered here instead of on the audio thread,
    // so no sound is lost when the simulation runs faster than real time.
    std::vector<int16_t> buffer(SampleRate);
    simulator->readAudioOutput(SampleRate, buffer.data());

    SoundStudio studio;
    studio.setLoad(request.load);

    const double dt = 1 / 60.0;
    auto runFrame = [&]() {
        simulator->m_starterMotor.m_enabled = false;
        loaded.transmission->setClutchPressure(1.0);
        studio.apply(dt, simulator, engine, loaded.transmission);

        simulator->startFrame(dt);
        while (simulator->simulateStep()) { /* void */ }
        simulator->endFrame();
        simulator->synthesizer().renderAudio();
        return simulator->readAudioOutput(SampleRate, buffer.data());
    };

    // The dyno gets every engine running, including ones that are hard to start
    studio.setMode(SoundStudio::Mode::Cruise);
    studio.setTargetRpm(1500);
    for (int i = 0; i < 60; ++i) runFrame();

    studio.setMode(request.mode);
    studio.setTargetRpm(request.rpm);
    bool ready = false;
    for (int i = 0; i < 60 * 8 && !(ready && i >= 60 * 2); ++i) {
        runFrame();
        // Bouncing off the limiter is never steady; reaching it is enough
        ready = ready || studio.isSteady()
            || (request.mode == SoundStudio::Mode::Limiter
                && engine->getRpm() > 0.95 * studio.effectiveTargetRpm(engine));
    }

    // 3. Record
    const size_t length = (size_t)(std::max(1.0, std::min(30.0, request.seconds)) * SampleRate);
    std::vector<int16_t> audio;
    double rpmSum = 0;
    int frames = 0;
    while (ready && audio.size() < length + loopPadding()) {
        const int count = runFrame();
        audio.insert(audio.end(), buffer.begin(), buffer.begin() + count);
        rpmSum += engine->getRpm();
        ++frames;

        if (!std::isfinite(rpmSum) || engine->getRpm() < 100) ready = false;
    }

    std::string name = request.name;
    if (name.empty()) {
        name = request.engineName + " - " + SoundStudio::modeName(request.mode);
        if (SoundStudio::usesTargetRpm(request.mode)) {
            // The speed that was really held; the redline limits what is asked for
            name += " - " + std::to_string((int)std::lround(studio.effectiveTargetRpm(engine))) + "rpm";
        }
    }

    destroy(&loaded, simulator);

    if (!ready) {
        result.error = "This engine could not hold that sound. Try another rpm or sound.";
        return result;
    }

    // 4. Save
    makeLoop(&audio, length);

    WavRecorder recorder;
    if (!recorder.start(WavRecorder::uniquePath(request.folder, name), SampleRate)) {
        result.error = "Could not write to " + request.folder;
        return result;
    }
    recorder.addSamples(audio.data(), (int)audio.size());
    result.seconds = recorder.getSeconds();
    result.averageRpm = rpmSum / frames;
    const std::string path = recorder.stop();

    std::error_code ec;
    if (fs::file_size(path, ec) != 44 + audio.size() * 2 || ec) {
        result.error = "The sound could not be saved completely. Is the disk full?";
        return result;
    }

    result.path = path;
    return result;
}
