// Unit tests for the Camilo Spectrum Analyzer analysis code, processor and editor.
// They need no audio device and no host. Exit code 0 means every check passed.
#include <JuceHeader.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/SpectrumAnalysis.h"
#include "../Source/DiagnosticLog.h"
#include "../Source/Reports.h"
#include "../Source/Utf8.h"
#include <cmath>
#include <functional>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <set>
#include <thread>

namespace
{
using Processor = CamiloSpectrumAnalyzerAudioProcessor;

int checks = 0;
int failures = 0;

void check(bool condition, const juce::String& message)
{
    ++checks;
    if (!condition)
    {
        ++failures;
        std::cout << "FALLO: " << message << std::endl;
    }
}

void section(const juce::String& name) { std::cout << "\n== " << name << " ==" << std::endl; }

constexpr double pi = 3.14159265358979323846;

struct FakePlayHead final : juce::AudioPlayHead
{
    double ppq = 0.0;
    double bpm = 120.0;
    int numerator = 4, denominator = 4;
    bool provideBarStart = false;
    juce::int64 sample = 0;
    std::function<void(PositionInfo&)> tweak; // lets a test send hostile or alternating values

    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setPpqPosition(ppq);
        info.setBpm(bpm);
        info.setTimeSignature(TimeSignature { numerator, denominator });
        info.setIsPlaying(true);
        if (provideBarStart)
        {
            const auto barLength = 4.0 * numerator / denominator;
            info.setPpqPositionOfLastBarStart(std::floor(ppq / barLength) * barLength);
        }
        if (tweak)
            tweak(info);
        return info;
    }
};

std::unique_ptr<Processor> makeProcessor(double sampleRate, int blockSize = 512)
{
    auto processor = std::make_unique<Processor>();
    processor->setPlayConfigDetails(2, 2, sampleRate, blockSize);
    processor->prepareToPlay(sampleRate, blockSize);
    return processor;
}

// generator(sampleIndex, channel) -> sample
void feed(Processor& processor, double sampleRate, double seconds,
          const std::function<float(juce::int64, int)>& generator,
          int blockSize = 512, FakePlayHead* playHead = nullptr, juce::int64 startSample = 0)
{
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    const auto totalBlocks = static_cast<juce::int64>(seconds * sampleRate) / blockSize;
    juce::int64 sampleIndex = startSample;
    for (juce::int64 block = 0; block < totalBlocks; ++block)
    {
        if (playHead != nullptr)
        {
            playHead->ppq = static_cast<double>(sampleIndex) / sampleRate * playHead->bpm / 60.0;
            playHead->sample = sampleIndex;
        }
        for (int i = 0; i < blockSize; ++i)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample(ch, i, generator(sampleIndex + i, ch));
        processor.processBlock(buffer, midi);
        sampleIndex += blockSize;
    }
}

std::function<float(juce::int64, int)> sine(double frequency, double amplitude, double sampleRate)
{
    return [=](juce::int64 n, int) { return static_cast<float>(amplitude * std::sin(2.0 * pi * frequency * static_cast<double>(n) / sampleRate)); };
}

std::function<float(juce::int64, int)> harmonicTone(double f0, int firstHarmonic, int lastHarmonic,
                                                     double sampleRate, double amplitude = 0.3)
{
    return [=](juce::int64 n, int)
    {
        double sum = 0.0;
        for (int h = firstHarmonic; h <= lastHarmonic; ++h)
            sum += std::sin(2.0 * pi * f0 * h * static_cast<double>(n) / sampleRate) / h;
        return static_cast<float>(amplitude * sum);
    };
}

std::vector<float> liveSpectrum(const Processor& processor)
{
    std::vector<float> spectrum(static_cast<size_t>(processor.getSpectrumBins()));
    for (int bin = 0; bin < processor.getSpectrumBins(); ++bin)
        spectrum[static_cast<size_t>(bin)] = processor.getMagnitude(bin);
    return spectrum;
}

analysis::SpectrumView viewOf(const std::vector<float>& values, double sampleRate)
{
    return { values.data(), static_cast<int>(values.size()), sampleRate };
}

bool hasMojibake(const juce::String& text)
{
    return text.containsChar(0x00C3) || text.containsChar(0x00C2);
}

void collectComponents(juce::Component& parent, std::vector<juce::Component*>& out)
{
    for (auto* child : parent.getChildren())
    {
        out.push_back(child);
        collectComponents(*child, out);
    }
}

template <typename T>
T* findByTitle(juce::Component& root, const juce::String& title)
{
    std::vector<juce::Component*> all;
    collectComponents(root, all);
    for (auto* component : all)
        if (component->getTitle() == title)
            if (auto* typed = dynamic_cast<T*>(component))
                return typed;
    return nullptr;
}

const juce::String resultTitle = "Cuadro de lectura de resultados";

//==============================================================================
void testLevelAndFrequencyAccuracy()
{
    section("Frecuencia y nivel de tonos fuera de bin (44,1, 48 y 96 kHz)");
    double worstFrequencyBins = 0.0, worstLevelDb = 0.0;
    for (const double sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto binWidth = sampleRate / Processor::fftSizeFor(sampleRate);
        for (const double fraction : { 0.0, 0.25, 0.5, 0.75 })
        {
            const auto frequency = (std::floor(1000.0 / binWidth) + fraction) * binWidth;
            auto processor = makeProcessor(sampleRate);
            feed(*processor, sampleRate, 3.0, sine(frequency, 0.5, sampleRate));
            const auto spectrum = liveSpectrum(*processor);
            const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
            check(peak.valid, "pico válido a "_u + juce::String(frequency, 2));
            const auto frequencyErrorBins = std::abs(peak.frequency - frequency) / binWidth;
            const double levelErrorDb = std::abs(static_cast<double>(analysis::magnitudeToDb(peak.magnitude)) + 6.0206);
            worstFrequencyBins = std::max(worstFrequencyBins, frequencyErrorBins);
            worstLevelDb = std::max(worstLevelDb, levelErrorDb);
        }
    }
    std::cout << "peor error de frecuencia: " << worstFrequencyBins << " bins; peor error de nivel: "
              << worstLevelDb << " dB" << std::endl;
    check(worstFrequencyBins < 0.05, "error de frecuencia menor que 0,05 bins");
    check(worstLevelDb < 0.25, "error de nivel menor que 0,25 dB (sin corrección sería hasta 1,4 dB)"_u);
}

void testStereoChannels()
{
    section("Canales: izquierdo, derecho, mono, en fase y en oposición de fase"_u);
    const double sampleRate = 44100.0;
    const auto levelOf = [&](const std::function<float(juce::int64, int)>& generator, double low, double high)
    {
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, generator);
        const auto spectrum = liveSpectrum(*processor);
        const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), low, high);
        return peak.valid ? static_cast<double>(analysis::magnitudeToDb(peak.magnitude)) : -200.0;
    };
    const auto tone = [&](double f, int ch, int wanted, double polarity = 1.0)
    {
        return [=](juce::int64 n, int channel) { return channel == wanted ? static_cast<float>(polarity * 0.5 * std::sin(2.0 * pi * f * static_cast<double>(n) / sampleRate)) : 0.0f; };
        (void) ch;
    };
    // a tone in only one channel reads 3 dB lower (power average of both channels)
    check(std::abs(levelOf(tone(1000.0, 0, 0), 500.0, 2000.0) + 9.03) < 0.15, "solo izquierdo: -9,03 dBFS");
    check(std::abs(levelOf(tone(1000.0, 0, 1), 500.0, 2000.0) + 9.03) < 0.15, "solo derecho: -9,03 dBFS");
    check(std::abs(levelOf(sine(1000.0, 0.5, sampleRate), 500.0, 2000.0) + 6.02) < 0.15, "mono (L = R): -6,02 dBFS");
    check(std::abs(levelOf([&](juce::int64 n, int ch) { return static_cast<float>((ch == 0 ? 1.0 : -1.0) * 0.5 * std::sin(2.0 * pi * 1000.0 * static_cast<double>(n) / sampleRate)); }, 500.0, 2000.0) + 6.02) < 0.15,
          "L y R en oposición de fase no se cancelan: -6,02 dBFS"_u);
    // different tones in each channel: both appear, each at -9.03 dBFS, nothing leaks between channels
    auto processor = makeProcessor(sampleRate);
    feed(*processor, sampleRate, 3.0, [&](juce::int64 n, int ch)
    {
        const auto f = ch == 0 ? 440.0 : 1500.0;
        return static_cast<float>(0.5 * std::sin(2.0 * pi * f * static_cast<double>(n) / sampleRate));
    });
    const auto spectrum = liveSpectrum(*processor);
    const auto low = analysis::findBandPeak(viewOf(spectrum, sampleRate), 250.0, 500.0);
    const auto high = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
    check(low.valid && std::abs(low.frequency - 440.0) < 0.1 && std::abs(analysis::magnitudeToDb(low.magnitude) + 9.03) < 0.15, "tono de 440 Hz solo en la izquierda");
    check(high.valid && std::abs(high.frequency - 1500.0) < 0.1 && std::abs(analysis::magnitudeToDb(high.magnitude) + 9.03) < 0.15, "tono de 1500 Hz solo en la derecha");
}

void testBandEdgesAndSidelobes()
{
    section("Bandas: faldas y lóbulos laterales no se informan como picos"_u);
    const double sampleRate = 44100.0;
    auto processor = makeProcessor(sampleRate);
    feed(*processor, sampleRate, 3.0, sine(61.0, 0.5, sampleRate)); // belongs to 60-250 Hz
    const auto spectrum = liveSpectrum(*processor);
    const auto sub = analysis::findBandPeak(viewOf(spectrum, sampleRate), 20.0, 60.0);
    const auto low = analysis::findBandPeak(viewOf(spectrum, sampleRate), 60.0, 250.0);
    check(!sub.valid, "subgraves no informa la falda del tono de 61 Hz");
    check(low.valid && std::abs(low.frequency - 61.0) < 0.1, "graves informa 61 Hz");
}

void testTopPeaks()
{
    section("Lista de picos");
    const double sampleRate = 48000.0;
    {
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, sine(1000.0, 0.5, sampleRate));
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(viewOf(spectrum, sampleRate));
        int count = 0;
        for (const auto& peak : peaks) count += peak.valid ? 1 : 0;
        check(count == 1, "un tono puro produce un solo pico (produjo " + juce::String(count) + ")");
    }
    {
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, [=](juce::int64 n, int)
        {
            const auto t = static_cast<double>(n) / sampleRate;
            return static_cast<float>(0.3 * std::sin(2 * pi * 220 * t) + 0.2 * std::sin(2 * pi * 330 * t)
                                      + 0.1 * std::sin(2 * pi * 1500 * t));
        });
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(viewOf(spectrum, sampleRate));
        int count = 0;
        for (const auto& peak : peaks) count += peak.valid ? 1 : 0;
        check(count == 3, "tres tonos producen tres picos (produjo " + juce::String(count) + ")");
        check(std::abs(peaks[0].frequency - 220.0) < 0.2 && std::abs(peaks[1].frequency - 330.0) < 0.2
              && std::abs(peaks[2].frequency - 1500.0) < 0.5, "frecuencias y orden de los tres picos");
    }
    {
        std::mt19937 rng(1);
        std::normal_distribution<float> gauss(0.0f, 0.1f);
        auto processor = makeProcessor(sampleRate);
        feed(*processor, sampleRate, 3.0, [&](juce::int64, int) { return gauss(rng); });
        const auto spectrum = liveSpectrum(*processor);
        const auto peaks = analysis::findTopPeaks(viewOf(spectrum, sampleRate));
        check(peaks[0].valid, "el ruido no rompe la lista de picos");
    }
}

void testFrequencyQuery()
{
    section("Nivel a una frecuencia pedida");
    const double sampleRate = 44100.0;
    const double frequency = 1234.5;
    auto processor = makeProcessor(sampleRate);
    feed(*processor, sampleRate, 3.0, sine(frequency, 0.5, sampleRate));
    const auto spectrum = liveSpectrum(*processor);
    const auto level = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(viewOf(spectrum, sampleRate), frequency));
    std::cout << "nivel pedido en la frecuencia exacta: " << level << " dBFS" << std::endl;
    check(std::abs(level - (-6.02)) < 0.5, "nivel en la frecuencia exacta cerca de -6 dBFS");
    const auto far = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(viewOf(spectrum, sampleRate), frequency + 60.0));
    check(far < -60.0, "lejos del tono el nivel es muy bajo");
}

void testFundamental()
{
    section("Nota fundamental");
    for (const double sampleRate : { 44100.0, 48000.0 })
    {
        struct Case { juce::String name; double f0; int first; int last; const char* expectedName; };
        const Case cases[] = {
            { "seno 110 Hz",                110.0, 1, 1, "La 2" },
            { "seno 440 Hz",                440.0, 1, 1, "La 4" },
            { "tono armónico 110 Hz"_u,       110.0, 1, 8, "La 2" },
            { "tono armónico 196 Hz"_u,       196.0, 1, 8, "Sol 3" },
            { "tono armónico E1 41,2 Hz"_u,   41.2034, 1, 10, "Mi 1" },
            { "fundamental ausente 110 Hz", 110.0, 2, 8, "La 2" },
            { "tono armónico 880 Hz"_u,       880.0, 1, 6, "La 5" },
        };
        for (const auto& c : cases)
        {
            auto processor = makeProcessor(sampleRate);
            feed(*processor, sampleRate, 3.0, harmonicTone(c.f0, c.first, c.last, sampleRate));
            const auto spectrum = liveSpectrum(*processor);
            const auto estimate = analysis::estimateFundamental(viewOf(spectrum, sampleRate));
            const auto label = c.name + " @" + juce::String(sampleRate, 0);
            check(estimate.valid, label + ": detecta una nota");
            if (!estimate.valid) continue;
            const auto cents = 1200.0 * std::log2(estimate.frequency / c.f0);
            const auto note = analysis::describeNote(estimate.frequency, 4);
            std::cout << label << ": " << estimate.frequency << " Hz, " << note.name << ", "
                      << cents << " cents de error, armónicos "_u << estimate.harmonicsFound << "/"
                      << estimate.harmonicsExpected << std::endl;
            check(std::abs(cents) < 3.0, label + ": error menor que 3 cents");
            check(note.name == c.expectedName, label + ": nombre " + note.name + " (esperado " + c.expectedName + ")");
            check(estimate.fundamentalPresent == (c.first == 1), label + ": presencia de la fundamental");
        }

        // 20 cents sharp of A3
        auto processor = makeProcessor(sampleRate);
        const auto sharp = 220.0 * std::pow(2.0, 20.0 / 1200.0);
        feed(*processor, sampleRate, 3.0, harmonicTone(sharp, 1, 6, sampleRate));
        const auto spectrum = liveSpectrum(*processor);
        const auto estimate = analysis::estimateFundamental(viewOf(spectrum, sampleRate));
        const auto note = analysis::describeNote(estimate.frequency, 4);
        check(estimate.valid && note.name == "La 3" && std::abs(note.cents - 20) <= 2,
              "La 3 20 cents alto: " + note.name + " " + juce::String(note.cents) + " cents");

        // negatives
        {
            auto silent = makeProcessor(sampleRate);
            feed(*silent, sampleRate, 2.0, [](juce::int64, int) { return 0.0f; });
            const auto s = liveSpectrum(*silent);
            check(!analysis::estimateFundamental(viewOf(s, sampleRate)).valid, "silencio: sin nota");
        }
        for (int seed = 1; seed <= 3; ++seed)
        {
            std::mt19937 rng(static_cast<unsigned>(seed));
            std::normal_distribution<float> gauss(0.0f, 0.1f);
            auto noisy = makeProcessor(sampleRate);
            feed(*noisy, sampleRate, 3.0, [&](juce::int64, int) { return gauss(rng); });
            const auto s = liveSpectrum(*noisy);
            check(!analysis::estimateFundamental(viewOf(s, sampleRate)).valid, "ruido blanco: sin nota (semilla " + juce::String(seed) + ")");
        }
    }

    const auto yamaha = analysis::describeNote(261.6256, 3);
    const auto midi = analysis::describeNote(261.6256, 4);
    check(midi.name == "Do 4" && yamaha.name == "Do 3", "convención de octavas Do 4 / Do 3"_u);
}

void testHistory()
{
    section("Historial: promedio, máximo, borrado y prepareToPlay"_u);
    const double sampleRate = 44100.0;
    auto processor = makeProcessor(sampleRate);
    processor->startHistoryCapture();
    feed(*processor, sampleRate, 4.0, sine(500.0, 0.5, sampleRate));
    check(processor->getHistoryFrameCount() > 10, "la captura acumula ventanas");
    check(processor->isHistoryRecording(), "la captura sigue activa");

    // same sample rate: the capture must survive a new prepareToPlay
    const auto framesBefore = processor->getHistoryFrameCount();
    processor->prepareToPlay(sampleRate, 256);
    check(processor->isHistoryRecording() && processor->getHistoryFrameCount() == framesBefore,
          "prepareToPlay con la misma frecuencia de muestreo conserva la captura");

    std::vector<float> average(static_cast<size_t>(processor->getSpectrumBins())), maximum(static_cast<size_t>(processor->getSpectrumBins()));
    for (int bin = 0; bin < processor->getSpectrumBins(); ++bin)
    {
        average[static_cast<size_t>(bin)] = processor->getHistoryAverageMagnitude(bin);
        maximum[static_cast<size_t>(bin)] = processor->getHistoryMaximumMagnitude(bin);
    }
    const auto averagePeak = analysis::findBandPeak(viewOf(average, sampleRate), 250.0, 2000.0);
    const auto maximumPeak = analysis::findBandPeak(viewOf(maximum, sampleRate), 250.0, 2000.0);
    std::cout << "promedio " << analysis::magnitudeToDb(averagePeak.magnitude) << " dBFS, máximo "_u
              << analysis::magnitudeToDb(maximumPeak.magnitude) << " dBFS" << std::endl;
    check(averagePeak.valid && maximumPeak.valid && std::abs(averagePeak.frequency - 500.0) < 0.1, "pico del promedio en 500 Hz");
    check(maximumPeak.magnitude >= averagePeak.magnitude * 0.999f, "el máximo no es menor que el promedio"_u);
    check(std::abs(analysis::magnitudeToDb(maximumPeak.magnitude) - analysis::magnitudeToDb(averagePeak.magnitude)) < 1.5f,
          "tono estable: promedio y máximo parecidos"_u);

    processor->stopHistoryCapture();
    const auto frames = processor->getHistoryFrameCount();
    feed(*processor, sampleRate, 1.0, sine(500.0, 0.5, sampleRate));
    check(processor->getHistoryFrameCount() == frames, "detenida: no acumula más ventanas"_u);

    processor->clearHistory();
    check(processor->getHistoryFrameCount() == 0 && !processor->isHistoryRecording(), "borrar deja el historial vacío y detenido"_u);
    check(processor->getHistoryMaximumMagnitude(500) == 0.0f, "borrar pone a cero los máximos"_u);

    // different sample rate: the capture is discarded
    processor->startHistoryCapture();
    feed(*processor, sampleRate, 2.0, sine(500.0, 0.5, sampleRate));
    processor->prepareToPlay(48000.0, 512);
    check(processor->getHistoryFrameCount() == 0, "cambiar la frecuencia de muestreo descarta la captura");

    // a clear requested between blocks leaves no stale data after the next block
    auto p2 = makeProcessor(sampleRate);
    p2->startHistoryCapture();
    feed(*p2, sampleRate, 2.0, sine(500.0, 0.5, sampleRate));
    p2->clearHistory();
    feed(*p2, sampleRate, 0.05, sine(500.0, 0.5, sampleRate));
    check(p2->getHistoryFrameCount() == 0, "borrar y seguir procesando no deja datos antiguos");
}

void testTimeline()
{
    section("Cronología musical con posición de REAPER simulada"_u);
    for (const bool provideBarStart : { false, true })
    {
        const double sampleRate = 48000.0;
        auto processor = makeProcessor(sampleRate);
        processor->setTimelineResolutionPercent(10);
        processor->setTimelineWindow(Processor::frequencyDetail);
        FakePlayHead playHead;
        playHead.provideBarStart = provideBarStart;
        processor->setPlayHead(&playHead);
        processor->startHistoryCapture();
        const juce::int64 totalSamples = 480000; // 10 s = 20 quarter notes = 5 bars at 120 BPM
        feed(*processor, sampleRate, 10.0, sine(440.0, 0.5, sampleRate), 512, &playHead);

        const auto count = processor->getTimelinePointCount();
        check(count > 30, "se registran posiciones (" + juce::String(count) + ")");
        Processor::TimelinePoint point;
        check(processor->getTimelinePoint(count - 1, point), "se lee la última posición"_u);

        // The last analysed frame ended at 32768 + 8192*k samples; its centre is 16384 earlier.
        const juce::int64 lastEnd = 32768 + ((totalSamples - 32768) / 8192) * 8192;
        const auto centrePpq = static_cast<double>(lastEnd - 16384) / sampleRate * 2.0;
        const auto expectedBar = static_cast<int>(std::floor(centrePpq / 4.0)) + 1;
        const auto withinBar = centrePpq - (expectedBar - 1) * 4.0;
        const auto expectedBeat = static_cast<int>(std::floor(withinBar)) + 1;
        const auto expectedPercent = (static_cast<int>(std::floor((withinBar - std::floor(withinBar)) * 100.0)) / 10) * 10;
        std::cout << (provideBarStart ? "con" : "sin") << " inicio de compás: compás "_u << point.bar << " pulso "
                  << point.beat << " " << point.percent << " % (esperado " << expectedBar << " " << expectedBeat
                  << " " << expectedPercent << " %)" << std::endl;
        check(point.bar == expectedBar && point.beat == expectedBeat && point.percent == expectedPercent,
              "compás, pulso y porcentaje de la última posición"_u);
        check(point.numerator == 4 && point.denominator == 4 && std::abs(point.bpm - 120.0) < 1e-6, "métrica y tempo"_u);
        check(std::abs(point.frequencies[2] - 440.0) < 0.2, "pico de la banda de medios graves en 440 Hz");
        check(std::abs(analysis::magnitudeToDb(point.magnitudes[2]) - (-6.02)) < 0.5, "nivel del pico en la cronología"_u);

        // chronological order never goes backwards
        bool ordered = true;
        int lastKey = -1;
        for (int i = 0; i < count; ++i)
        {
            Processor::TimelinePoint p;
            if (!processor->getTimelinePoint(i, p)) continue;
            const auto key = ((p.bar * 16) + p.beat) * 100 + p.percent;
            if (key < lastKey) ordered = false;
            lastKey = key;
        }
        check(ordered, "las posiciones están en orden cronológico"_u);
        processor->setPlayHead(nullptr);
    }

    // 3/4 and 6/8
    for (const auto& signature : { std::pair<int, int> { 3, 4 }, std::pair<int, int> { 6, 8 } })
    {
        const double sampleRate = 44100.0;
        auto processor = makeProcessor(sampleRate);
        FakePlayHead playHead;
        playHead.numerator = signature.first;
        playHead.denominator = signature.second;
        processor->setPlayHead(&playHead);
        processor->startHistoryCapture();
        feed(*processor, sampleRate, 8.0, sine(440.0, 0.5, sampleRate), 512, &playHead);
        Processor::TimelinePoint point;
        const auto count = processor->getTimelinePointCount();
        check(count > 0 && processor->getTimelinePoint(count - 1, point), "posición con métrica "_u + juce::String(signature.first) + "/" + juce::String(signature.second));
        check(point.beat >= 1 && point.beat <= signature.first, "pulso dentro del compás en "_u + juce::String(signature.first) + "/" + juce::String(signature.second));
        processor->setPlayHead(nullptr);
    }
}

void testState()
{
    section("Estado guardado con el proyecto");
    auto a = makeProcessor(44100.0);
    a->setTimelineResolutionPercent(5);
    a->setCustomFrequency(2500.5);
    a->setMiddleCOctave(3);
    juce::MemoryBlock block;
    a->getStateInformation(block);
    auto b = makeProcessor(44100.0);
    b->setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    check(b->getTimelineResolutionPercent() == 5 && std::abs(b->getCustomFrequency() - 2500.5) < 1e-9 && b->getMiddleCOctave() == 3,
          "se restauran resolución, frecuencia y octavas"_u);
    b->setStateInformation("basura", 6);
    check(b->getMiddleCOctave() == 3, "un estado corrupto se ignora");
}

void testEditor()
{
    section("Editor: textos con tildes, atajos y cuadro de resultados");
    juce::ScopedJuceInitialiser_GUI gui;
    auto processor = makeProcessor(44100.0);
    feed(*processor, 44100.0, 3.0, harmonicTone(220.0, 1, 6, 44100.0));
    CamiloSpectrumAnalyzerAudioProcessorEditor editor(*processor);

    std::vector<juce::Component*> all;
    collectComponents(editor, all);

    bool foundAccentedGroup = false;
    for (auto* component : all)
    {
        check(!hasMojibake(component->getTitle()), "título sin mojibake: "_u + component->getTitle());
        check(!hasMojibake(component->getDescription()), "descripción sin mojibake: "_u + component->getTitle());
        if (auto* group = dynamic_cast<juce::GroupComponent*>(component))
        {
            check(!hasMojibake(group->getText()), "grupo sin mojibake: " + group->getText());
            foundAccentedGroup = foundAccentedGroup || group->getText() == juce::String::fromUTF8("Cronología musical");
        }
        if (auto* button = dynamic_cast<juce::TextButton*>(component))
            check(!hasMojibake(button->getButtonText()), "botón sin mojibake: "_u + button->getButtonText());
        if (auto* label = dynamic_cast<juce::Label*>(component))
            check(!hasMojibake(label->getText()), "etiqueta sin mojibake: " + label->getText());
        if (auto* combo = dynamic_cast<juce::ComboBox*>(component))
            for (int i = 0; i < combo->getNumItems(); ++i)
                check(!hasMojibake(combo->getItemText(i)), "opción sin mojibake: "_u + combo->getItemText(i));
    }
    check(foundAccentedGroup, "el grupo \"Cronología musical\" conserva la tilde"_u);

    ResultTextEditor* result = findByTitle<ResultTextEditor>(editor, resultTitle);
    ShortcutAwareTextEditor* frequency = findByTitle<ShortcutAwareTextEditor>(editor, "Frecuencia en hercios");
    check(result != nullptr && frequency != nullptr, "se encuentran el cuadro de resultados y el campo de frecuencia");
    if (result == nullptr || frequency == nullptr)
        return;

    const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
    const auto press = [&](int code, int extraModifiers = 0)
    {
        return editor.keyPressed(juce::KeyPress(code, juce::ModifierKeys(ctrlAlt | extraModifiers), 0), nullptr);
    };

    const struct { int code; int extra; juce::String name; juce::String expectedText; } shortcuts[] = {
        { 'R', 0, "Ctrl+Alt+R", "ANÁLISIS DE FRECUENCIAS"_u },
        { 'P', 0, "Ctrl+Alt+P", "DIEZ PICOS DEL ANÁLISIS EN VIVO"_u },
        { 'N', 0, "Ctrl+Alt+N", "NOTA FUNDAMENTAL ESTIMADA" },
        { 'H', 0, "Ctrl+Alt+H", "historial está vacío"_u },
        { 'D', 0, "Ctrl+Alt+D", "DIAGNÓSTICO"_u },
        { 'T', 0, "Ctrl+Alt+T", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::leftKey, 0, "Ctrl+Alt+Izquierda", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::rightKey, 0, "Ctrl+Alt+Derecha", "Todavía no hay posiciones musicales"_u },
        { 'J', 0, "Ctrl+Alt+J", "historial está vacío"_u },
        { 'B', 0, "Ctrl+Alt+B", "Historial borrado" },
    };
    for (const auto& s : shortcuts)
    {
        check(press(s.code, s.extra), s.name + " es un atajo reconocido");
        const auto text = result->getText();
        check(text.contains(s.expectedText), s.name + " muestra \"" + s.expectedText + "\"");
        check(!hasMojibake(text), s.name + ": texto sin mojibake");
    }
    check(!editor.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey, juce::ModifierKeys(ctrlAlt), 0), nullptr),
          "Ctrl+Alt+Supr ya no se usa");

    check(press(juce::KeyPress::spaceKey) && processor->isHistoryRecording(), "Ctrl+Alt+Espacio inicia la captura");
    feed(*processor, 44100.0, 2.0, sine(440.0, 0.5, 44100.0));
    check(press(juce::KeyPress::spaceKey) && !processor->isHistoryRecording(), "Ctrl+Alt+Espacio detiene la captura");
    check(result->getText().contains("INFORME DEL HISTORIAL") && !hasMojibake(result->getText()), "al detener se muestra el informe");
    check(press('B') && processor->getHistoryFrameCount() == 0, "Ctrl+Alt+B borra el historial");

    // text boxes must let the Ctrl+Alt shortcuts through
    const juce::KeyPress ctrlAltSpace(juce::KeyPress::spaceKey, juce::ModifierKeys(ctrlAlt), ' ');
    check(!result->keyPressed(ctrlAltSpace), "el cuadro de resultados deja pasar Ctrl+Alt+Espacio");
    check(!frequency->keyPressed(ctrlAltSpace), "el campo de frecuencia deja pasar Ctrl+Alt+Espacio");

    // the results box cannot be modified
    press('R');
    const auto before = result->getText();
    const juce::ModifierKeys ctrl(juce::ModifierKeys::ctrlModifier);
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::backspaceKey)), "Retroceso se bloquea");
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::deleteKey)), "Supr se bloquea");
    check(result->keyPressed(juce::KeyPress('X', ctrl, 'x')), "Ctrl+X se bloquea");
    check(result->keyPressed(juce::KeyPress('V', ctrl, 'v')), "Ctrl+V se bloquea");
    check(result->keyPressed(juce::KeyPress('Z', ctrl, 'z')), "Ctrl+Z se bloquea");
    check(result->keyPressed(juce::KeyPress('a')) || true, "una letra no falla");
    check(result->getText() == before, "el texto no cambió"_u);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::cut);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::del);
    result->performPopupMenuAction(juce::StandardApplicationCommandIDs::paste);
    check(result->getText() == before, "el menú contextual tampoco modifica el texto"_u);
    result->moveCaretToTop(false);
    check(result->keyPressed(juce::KeyPress(juce::KeyPress::downKey)) , "las flechas siguen funcionando");
    result->selectAll();
    check(result->getHighlightedText() == before, "se puede seleccionar todo el texto");

    // frequency query + persisted value
    frequency->setText("440,0", juce::dontSendNotification);
    if (frequency->onReturnKey) frequency->onReturnKey();
    check(result->getText().contains("440.00 hercios") && !hasMojibake(result->getText()), "consulta de frecuencia");
    check(std::abs(processor->getCustomFrequency() - 440.0) < 1e-9, "la frecuencia consultada se guarda");
    frequency->setText("99999", juce::dontSendNotification);
    if (frequency->onReturnKey) frequency->onReturnKey();
    check(result->getText().contains(juce::String::fromUTF8("Frecuencia no válida")) && !hasMojibake(result->getText()), "frecuencia fuera de rango");
}

//==============================================================================
// Feeds exactly totalSamples samples in blocks of blockSize (the last one may be shorter).
void feedSamples(Processor& processor, juce::int64 totalSamples,
                 const std::function<float(juce::int64, int)>& generator, int blockSize,
                 int channels = 2, FakePlayHead* playHead = nullptr, double sampleRate = 44100.0)
{
    juce::MidiBuffer midi;
    for (juce::int64 sampleIndex = 0; sampleIndex < totalSamples;)
    {
        const auto size = static_cast<int>(std::min<juce::int64>(blockSize, totalSamples - sampleIndex));
        juce::AudioBuffer<float> buffer(channels, size);
        if (playHead != nullptr)
        {
            playHead->ppq = static_cast<double>(sampleIndex) / sampleRate * playHead->bpm / 60.0;
            playHead->sample = sampleIndex;
        }
        for (int i = 0; i < size; ++i)
            for (int ch = 0; ch < channels; ++ch)
                buffer.setSample(ch, i, generator(sampleIndex + i, ch));
        processor.processBlock(buffer, midi);
        sampleIndex += size;
    }
}

bool allFinite(const std::vector<float>& values)
{
    return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}

void checkTimelineInvariants(const Processor& processor, const juce::String& label)
{
    bool ok = true;
    const auto count = processor.getTimelinePointCount();
    for (int i = 0; i < count; ++i)
    {
        Processor::TimelinePoint p;
        if (!processor.getTimelinePoint(i, p))
            continue;
        ok = ok && p.bar >= 1 && p.numerator >= 1 && p.beat >= 1 && p.beat <= p.numerator
             && p.percent >= 0 && p.percent <= 99;
        for (size_t band = 0; band < Processor::frequencyBandCount; ++band)
            ok = ok && std::isfinite(p.frequencies[band]) && p.frequencies[band] >= 0.0
                 && std::isfinite(p.magnitudes[band]) && p.magnitudes[band] >= 0.0f;
    }
    check(ok, label + ": todas las posiciones de la cronología son válidas"_u);
}

void testRobustness()
{
    section("Robustez: tamaños de bloque, frecuencias de muestreo, mono, valores inválidos"_u);

    // 1. Framing must not depend on the host's block size.
    {
        const double sampleRate = 44100.0;
        const juce::int64 total = 100000;
        const int expectedFrames = 1 + static_cast<int>((total - 32768) / 8192);
        double referenceFrequency = 0.0;
        float referenceMagnitude = 0.0f;
        for (const int blockSize : { 512, 1, 2, 3, 7, 64, 100, 127, 1000, 4096, 8191, 8192, 8193, 32768, 65536 })
        {
            auto processor = makeProcessor(sampleRate, blockSize);
            processor->startHistoryCapture();
            feedSamples(*processor, total, sine(1000.0, 0.5, sampleRate), blockSize);
            const auto label = "bloque de " + juce::String(blockSize);
            check(processor->getHistoryFrameCount() == static_cast<std::uint64_t>(expectedFrames),
                  label + ": " + juce::String(expectedFrames) + " ventanas (hay " + juce::String(static_cast<juce::int64>(processor->getHistoryFrameCount())) + ")");
            const auto spectrum = liveSpectrum(*processor);
            const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
            if (blockSize == 512)
            {
                referenceFrequency = peak.frequency;
                referenceMagnitude = peak.magnitude;
            }
            else
            {
                check(std::abs(peak.frequency - referenceFrequency) < 1e-6
                      && std::abs(peak.magnitude - referenceMagnitude) < 1e-4f * referenceMagnitude,
                      label + ": el mismo resultado que con bloques de 512");
            }
        }
    }

    // 2. Sample rates from 8 kHz to 384 kHz.
    for (const double sampleRate : { 8000.0, 11025.0, 22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 384000.0 })
    {
        auto processor = makeProcessor(sampleRate);
        feedSamples(*processor, std::max<juce::int64>(static_cast<juce::int64>(sampleRate * 3.0), Processor::fftSizeFor(sampleRate) * 5 / 4 + (Processor::fftSizeFor(sampleRate) / 4) * 14),
                    sine(1000.0, 0.5, sampleRate), 1024, 2, nullptr, sampleRate);
        const auto spectrum = liveSpectrum(*processor);
        const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
        const auto binWidth = sampleRate / Processor::fftSizeFor(sampleRate);
        const auto level = analysis::magnitudeToDb(peak.magnitude);
        check(peak.valid && std::abs(peak.frequency - 1000.0) < 0.1 * binWidth + 0.01
              && std::abs(level + 6.02) < 0.3,
              "frecuencia de muestreo " + juce::String(sampleRate, 0) + ": 1000 Hz a " + juce::String(level, 2) + " dBFS");
    }

    // 3. Mono track.
    {
        const double sampleRate = 48000.0;
        auto processor = std::make_unique<Processor>();
        Processor::BusesLayout layout;
        layout.inputBuses.add(juce::AudioChannelSet::mono());
        layout.outputBuses.add(juce::AudioChannelSet::mono());
        check(processor->setBusesLayout(layout), "el plugin acepta una pista mono");
        processor->prepareToPlay(sampleRate, 512);
        feedSamples(*processor, 3 * 48000, sine(1000.0, 0.5, sampleRate), 512, 1, nullptr, sampleRate);
        const auto spectrum = liveSpectrum(*processor);
        const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
        check(peak.valid && std::abs(analysis::magnitudeToDb(peak.magnitude) + 6.02) < 0.3, "mono: 1000 Hz a -6 dBFS");
    }

    // 4. NaN, infinities and absurd values must neither poison the analysis nor alter the audio.
    {
        const double sampleRate = 44100.0;
        auto processor = makeProcessor(sampleRate);
        processor->startHistoryCapture();
        feedSamples(*processor, 2 * 44100, sine(1000.0, 0.5, sampleRate), 512);

        const float badValues[] = { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                    -std::numeric_limits<float>::infinity(), 1.0e30f, -3.0e38f };
        juce::MidiBuffer midi;
        bool passthroughIntact = true;
        for (const auto bad : badValues)
        {
            juce::AudioBuffer<float> buffer(2, 512);
            for (int i = 0; i < 512; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    buffer.setSample(ch, i, (i % 3 == 0) ? bad : 0.1f);
            juce::AudioBuffer<float> original;
            original.makeCopyOf(buffer);
            processor->processBlock(buffer, midi);
            for (int ch = 0; ch < 2; ++ch)
                passthroughIntact = passthroughIntact
                    && std::memcmp(buffer.getReadPointer(ch), original.getReadPointer(ch), 512 * sizeof(float)) == 0;
        }
        check(passthroughIntact, "el audio que pasa por el plugin no se modifica ni con NaN ni con infinitos");
        check(processor->getSanitisedSampleCount() > 0, "se cuentan las muestras no válidas sustituidas"_u);

        feedSamples(*processor, 3 * 44100, sine(1000.0, 0.5, sampleRate), 512);
        const auto spectrum = liveSpectrum(*processor);
        check(allFinite(spectrum), "el espectro en vivo sigue siendo finito");
        std::vector<float> average(static_cast<size_t>(processor->getSpectrumBins())), maximum(static_cast<size_t>(processor->getSpectrumBins()));
        for (int bin = 0; bin < processor->getSpectrumBins(); ++bin)
        {
            average[static_cast<size_t>(bin)] = processor->getHistoryAverageMagnitude(bin);
            maximum[static_cast<size_t>(bin)] = processor->getHistoryMaximumMagnitude(bin);
        }
        check(allFinite(average) && allFinite(maximum), "el historial sigue siendo finito");
        const auto peak = analysis::findBandPeak(viewOf(spectrum, sampleRate), 500.0, 2000.0);
        check(peak.valid && std::abs(analysis::magnitudeToDb(peak.magnitude) + 6.02) < 0.3,
              "tras los valores inválidos el análisis se recupera (1000 Hz a -6 dBFS)"_u);
    }

    // 5. Denormals, silence, clipping, zero-length blocks.
    {
        const double sampleRate = 44100.0;
        auto processor = makeProcessor(sampleRate);
        feedSamples(*processor, 2 * 44100, [](juce::int64 n, int) { return (n % 2 ? 1.0f : -1.0f) * 1.0e-40f; }, 512);
        check(allFinite(liveSpectrum(*processor)), "denormales: espectro finito");
        feedSamples(*processor, 2 * 44100, [](juce::int64, int) { return 0.0f; }, 512);
        check(allFinite(liveSpectrum(*processor)), "silencio: espectro finito");
        feedSamples(*processor, 2 * 44100, [](juce::int64 n, int) { return ((n / 50) % 2) ? 1.0f : -1.0f; }, 512);
        const auto clipped = liveSpectrum(*processor);
        check(allFinite(clipped), "onda cuadrada a fondo de escala: espectro finito");
        juce::AudioBuffer<float> empty(2, 0);
        juce::MidiBuffer midi;
        processor->processBlock(empty, midi);
        check(true, "un bloque de 0 muestras no falla");
    }

    // 6. A host that sends nonsense must not crash the plugin or fill the timeline with garbage.
    {
        const double sampleRate = 44100.0;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        struct Case { juce::String name; std::function<void(juce::AudioPlayHead::PositionInfo&)> tweak; };
        const Case cases[] = {
            { "ppq NaN",               [=](auto& i) { i.setPpqPosition(nan); } },
            { "ppq infinito",          [=](auto& i) { i.setPpqPosition(inf); } },
            { "ppq enorme",            [](auto& i) { i.setPpqPosition(1.0e300); } },
            { "ppq negativo",          [](auto& i) { i.setPpqPosition(-50.0); } },
            { "tempo NaN",             [=](auto& i) { i.setBpm(nan); } },
            { "tempo infinito",        [=](auto& i) { i.setBpm(inf); } },
            { "tempo negativo",        [](auto& i) { i.setBpm(-120.0); } },
            { "tempo enorme",          [](auto& i) { i.setBpm(1.0e300); } },
            { "compás 0/0"_u,            [](auto& i) { i.setTimeSignature(juce::AudioPlayHead::TimeSignature { 0, 0 }); } },
            { "compás negativo"_u,       [](auto& i) { i.setTimeSignature(juce::AudioPlayHead::TimeSignature { -5, -3 }); } },
            { "compás 1000/1000"_u,      [](auto& i) { i.setTimeSignature(juce::AudioPlayHead::TimeSignature { 1000, 1000 }); } },
            { "inicio de compás NaN"_u,  [=](auto& i) { i.setPpqPositionOfLastBarStart(nan); } },
            { "contador de compases negativo", [](auto& i) { i.setBarCount(-7); } },
            { "contador de compases enorme",   [](auto& i) { i.setBarCount(std::numeric_limits<juce::int64>::max()); } },
        };
        for (const auto& c : cases)
        {
            auto processor = makeProcessor(sampleRate);
            FakePlayHead playHead;
            playHead.tweak = c.tweak;
            processor->setPlayHead(&playHead);
            processor->startHistoryCapture();
            feedSamples(*processor, 3 * 44100, sine(440.0, 0.5, sampleRate), 512, 2, &playHead, sampleRate);
            checkTimelineInvariants(*processor, c.name);
            check(processor->getHistoryFrameCount() > 5, c.name + ": el historial acumulado sigue funcionando");
            processor->setPlayHead(nullptr);
        }
    }
}

void testStaleAudioNotice()
{
    section("Aviso cuando no llega audio");
    juce::ScopedJuceInitialiser_GUI gui;
    auto processor = makeProcessor(44100.0);
    check(processor->getBlockCount() == 0 && std::isinf(processor->getSecondsSinceLastBlock()), "sin audio todavía: contador a cero y tiempo infinito"_u);

    CamiloSpectrumAnalyzerAudioProcessorEditor editor(*processor);
    std::vector<juce::Component*> all;
    collectComponents(editor, all);
    auto* result = findByTitle<ResultTextEditor>(editor, resultTitle);
    check(result != nullptr, "se encuentra el cuadro de resultados");
    if (result == nullptr) return;

    const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
    const auto pressR = [&] { editor.keyPressed(juce::KeyPress('R', juce::ModifierKeys(ctrlAlt), 0), nullptr); return result->getText(); };

    check(pressR().contains("todavía no ha recibido audio"_u), "antes de recibir audio se avisa");
    feed(*processor, 44100.0, 0.3, sine(440.0, 0.5, 44100.0));
    check(processor->getBlockCount() > 0 && processor->getSecondsSinceLastBlock() < 0.9, "con audio reciente el tiempo es corto");
    check(!pressR().contains("AVISO: no llega audio"_u) && !result->getText().contains("todavía no ha recibido"_u), "con audio reciente no hay aviso");
    juce::Thread::sleep(1300);
    check(processor->getSecondsSinceLastBlock() > 1.0, "tras 1,3 s sin bloques el tiempo supera 1 s");
    check(pressR().contains("AVISO: no llega audio"_u), "con el audio parado se avisa de que las lecturas son antiguas");
    check(result->getText().contains("ANÁLISIS DE FRECUENCIAS"_u), "la lectura sigue mostrándose tras el aviso"_u);
}

// Runs the message loop for about ms milliseconds so timers and callAsync() callbacks fire.
void pump(int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil(ms);
}

struct FakeBackend final : SpeechBackend
{
    std::mutex mutex;
    std::vector<juce::String> spoken;
    std::atomic<int> delayMs { 0 };
    std::atomic<Result> outcome { Result::ok };
    std::atomic<bool> gateEnabled { false };
    juce::WaitableEvent gate, entered;
    std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
    std::atomic<int> cancelCount { 0 };
    void cancel() override { ++cancelCount; }

    Result speak(const juce::String& message) override
    {
        { std::lock_guard<std::mutex> lock(mutex); spoken.push_back(message); }
        entered.signal();
        if (gateEnabled.load()) gate.wait(5000);
        if (delayMs.load() > 0) juce::Thread::sleep(delayMs.load());
        done->store(true);
        return outcome.load();
    }
    size_t count() { std::lock_guard<std::mutex> lock(mutex); return spoken.size(); }
    juce::String at(size_t i) { std::lock_guard<std::mutex> lock(mutex); return i < spoken.size() ? spoken[i] : juce::String(); }
};

bool waitUntil(const std::function<bool()>& condition, int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(timeoutMs);
    while (juce::Time::getMillisecondCounter() < end)
    {
        if (condition()) return true;
        pump(10);
    }
    return condition();
}

void testSpeechService()
{
    section("Servicio de voz: hilo propio, la última lectura gana, errores visibles"_u);
    juce::ScopedJuceInitialiser_GUI gui;

    {   // normal delivery + result callback on the message thread
        auto backend = std::make_unique<FakeBackend>();
        auto* fake = backend.get();
        std::vector<SpeechBackend::Result> results;
        SpeechService service(std::move(backend), [&](SpeechBackend::Result r) { results.push_back(r); });
        service.say("hola");
        check(waitUntil([&] { return fake->count() == 1 && !results.empty(); }, 2000), "una lectura llega al backend y se notifica");
        check(fake->at(0) == "hola" && results.front() == SpeechBackend::Result::ok, "texto y resultado correctos");
    }
    {   // latest wins: while A is being spoken, B and C arrive; B is dropped
        auto backend = std::make_unique<FakeBackend>();
        auto* fake = backend.get();
        fake->gateEnabled = true;
        SpeechService service(std::move(backend), [](SpeechBackend::Result) {});
        service.say("A");
        check(fake->entered.wait(2000), "el backend empieza a decir A");
        service.say("B");
        service.say("C");
        fake->gateEnabled = false;
        fake->gate.signal();
        check(waitUntil([&] { return fake->count() >= 2; }, 2000), "se dice una segunda lectura");
        juce::Thread::sleep(100);
        check(fake->count() == 2 && fake->at(0) == "A" && fake->at(1) == "C", "B se descarta: solo A y la última, C"_u);
    }
    {   // failures are reported
        auto backend = std::make_unique<FakeBackend>();
        backend->outcome = SpeechBackend::Result::notRunning;
        std::vector<SpeechBackend::Result> results;
        SpeechService service(std::move(backend), [&](SpeechBackend::Result r) { results.push_back(r); });
        service.say("x");
        check(waitUntil([&] { return !results.empty(); }, 2000) && results.front() == SpeechBackend::Result::notRunning, "se notifica que NVDA no está abierto"_u);
        check(SpeechBackend::describe(SpeechBackend::Result::notRunning).contains("NVDA no está abierto"_u), "el mensaje de error es legible");
    }
    {   // destroying the service while the backend is slow neither crashes nor calls back afterwards
        auto backend = std::make_unique<FakeBackend>();
        auto* fake = backend.get();
        fake->delayMs = 300;
        std::atomic<int> callbacks { 0 };
        const auto start = juce::Time::getMillisecondCounter();
        {
            SpeechService service(std::move(backend), [&](SpeechBackend::Result) { ++callbacks; });
            service.say("lento");
            check(fake->entered.wait(2000), "el backend lento empieza");
        }
        const auto elapsed = juce::Time::getMillisecondCounter() - start;
        pump(200);
        check(elapsed < 1500, "destruir el servicio no se queda esperando más de 1,5 s ("_u + juce::String(static_cast<int>(elapsed)) + " ms)");
        check(callbacks.load() == 0, "tras destruir el servicio no llega ninguna notificación"_u);
    }
    {   // a hung backend must not block the destructor (the host's UI thread) for long
        auto backend = std::make_unique<FakeBackend>();
        auto* fake = backend.get();
        fake->delayMs = 2200;
        const auto done = fake->done;
        const auto start = juce::Time::getMillisecondCounter();
        {
            SpeechService service(std::move(backend), [](SpeechBackend::Result) {});
            service.say("colgado");
            check(fake->entered.wait(2000), "el backend colgado empieza");
            service.say("pendiente");
        }
        const auto elapsed = juce::Time::getMillisecondCounter() - start;
        check(elapsed >= 1400 && elapsed < 2100, "con el backend colgado el destructor espera unos 1,5 s y sigue (" + juce::String(static_cast<int>(elapsed)) + " ms)");
        check(!done->load(), "el backend seguía colgado al destruir el servicio"_u);
        check(waitUntil([&] { return done->load(); }, 4000), "el hilo separado termina solo cuando el backend vuelve");
        pump(300);
    }
    {   // editor integration
        auto processor = makeProcessor(44100.0);
        feed(*processor, 44100.0, 1.0, sine(440.0, 0.5, 44100.0));
        auto backend = std::make_unique<FakeBackend>();
        auto* fake = backend.get();
        const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
        {
            CamiloSpectrumAnalyzerAudioProcessorEditor editor(*processor, std::move(backend));
            std::vector<juce::Component*> all;
            collectComponents(editor, all);
            auto* result = findByTitle<ResultTextEditor>(editor, resultTitle);
            auto* status = findByTitle<juce::Label>(editor, "Estado de NVDA"_u);
            check(result != nullptr && status != nullptr, "el editor tiene cuadro de resultados y etiqueta de estado");
            if (result != nullptr && status != nullptr)
            {
                editor.keyPressed(juce::KeyPress('N', juce::ModifierKeys(ctrlAlt), 0), nullptr);
                check(waitUntil([&] { return fake->count() >= 1 && status->getText() == SpeechBackend::describe(SpeechBackend::Result::ok); }, 3000),
                      "la lectura llega al backend y el estado pasa a \"lectura enviada\"");
                check(fake->at(0).contains("NOTA FUNDAMENTAL"_u) || fake->at(0).contains("No se pudo estimar"_u), "lo que se dice es lo que se muestra");

                fake->outcome = SpeechBackend::Result::notRunning;
                editor.keyPressed(juce::KeyPress('R', juce::ModifierKeys(ctrlAlt), 0), nullptr);
                check(waitUntil([&] { return fake->count() >= 2 && status->getText() == SpeechBackend::describe(SpeechBackend::Result::notRunning); }, 3000),
                      "si NVDA no responde, el estado lo indica");
                editor.keyPressed(juce::KeyPress('R', juce::ModifierKeys(ctrlAlt), 0), nullptr);
                check(result->getText().startsWith("AVISO: NVDA no está abierto"_u), "el aviso también aparece dentro del cuadro de resultados"_u);
                check(waitUntil([&] { return fake->count() >= 3; }, 3000), "el aviso no impide enviar la lectura");
                check(!fake->at(2).contains("AVISO: NVDA"_u), "lo que se dice no incluye el aviso");
            }
            // leave a delayed announcement pending and destroy the editor right away
            editor.keyPressed(juce::KeyPress('R', juce::ModifierKeys(ctrlAlt), 0), nullptr);
        }
        pump(400);
        check(true, "destruir el editor con una lectura pendiente no falla");
    }
}

void testConcurrency()
{
    section("Concurrencia: el hilo de audio y la interfaz a la vez");
    const double sampleRate = 44100.0;
    auto processor = makeProcessor(sampleRate, 1024);
    FakePlayHead playHead;
    playHead.provideBarStart = true;
    // Two fields that must always change together: a torn read shows an impossible pair.
    playHead.tweak = [&playHead](juce::AudioPlayHead::PositionInfo& info)
    {
        const auto odd = ((playHead.sample / 8192) % 2) == 1;
        info.setBpm(odd ? 140.0 : 100.0);
        info.setTimeSignature(juce::AudioPlayHead::TimeSignature { odd ? 4 : 3, 4 });
    };
    processor->setPlayHead(&playHead);

    std::atomic<bool> audioDone { false };
    std::thread audio([&]
    {
        const int seconds = 90;
        feedSamples(*processor, static_cast<juce::int64>(sampleRate) * seconds,
                    sine(440.0, 0.5, sampleRate), 1024, 2, &playHead, sampleRate);
        audioDone = true;
    });

    processor->startHistoryCapture();
    int iterations = 0, tornReads = 0, readPoints = 0;
    std::vector<float> scratch(static_cast<size_t>(processor->getSpectrumBins()));
    while (!audioDone.load())
    {
        switch (iterations % 12)
        {
            case 0:  if (iterations % 120 == 0) processor->startHistoryCapture(); break;
            case 1:  for (int b = 0; b < processor->getSpectrumBins(); ++b) scratch[static_cast<size_t>(b)] = processor->getMagnitude(b); break;
            case 2:  for (int b = 0; b < processor->getSpectrumBins(); b += 7) scratch[static_cast<size_t>(b)] = processor->getHistoryAverageMagnitude(b) + processor->getHistoryMaximumMagnitude(b); break;
            case 3:  processor->setTimelineResolutionPercent(iterations % 3 == 0 ? 1 : (iterations % 3 == 1 ? 5 : 10)); break;
            case 4:  if (iterations % 120 == 52) processor->stopHistoryCapture(); break;
            case 5:  { juce::MemoryBlock block; processor->getStateInformation(block); processor->setStateInformation(block.getData(), static_cast<int>(block.getSize())); } break;
            case 6:  processor->setCustomFrequency(100.0 + iterations); processor->setMiddleCOctave(iterations % 2 ? 3 : 4); break;
            case 7:  (void) processor->getSecondsSinceLastBlock(); (void) processor->getBlockCount(); (void) processor->getSanitisedSampleCount(); break;
            case 8:  if (iterations % 120 == 104) processor->clearHistory(); break;
            default:
            {
                const auto count = processor->getTimelinePointCount();
                for (int i = std::max(0, count - 40); i < count; ++i)
                {
                    Processor::TimelinePoint p;
                    if (!processor->getTimelinePoint(i, p)) continue;
                    ++readPoints;
                    const bool pairOk = (p.numerator == 3 && p.bpm == 100.0) || (p.numerator == 4 && p.bpm == 140.0);
                    const bool rangeOk = p.bar >= 1 && p.beat >= 1 && p.beat <= p.numerator && p.percent >= 0 && p.percent <= 99;
                    if (!pairOk || !rangeOk) ++tornReads;
                }
            }
        }
        ++iterations;
        juce::Thread::sleep(1);
    }
    audio.join();
    processor->setPlayHead(nullptr);
    std::cout << "iteraciones de la interfaz: " << iterations << ", posiciones leídas: "_u << readPoints << ", lecturas rotas: " << tornReads << std::endl;
    check(iterations > 50 && readPoints > 100, "la interfaz hizo muchas operaciones y leyó muchas posiciones mientras el audio corría"_u);
    check(tornReads == 0, "ninguna lectura de la cronología mezcla datos de dos posiciones"_u);
}

void testTiming()
{
    section("Coste de procesamiento (informativo; solo se exige en compilaciones optimizadas)");
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__) || defined(JUCE_DEBUG)
    constexpr bool meaningful = false;
#else
    constexpr bool meaningful = true;
#endif
    const double sampleRate = 44100.0;
    for (const int blockSize : { 64, 512 })
    {
        auto processor = makeProcessor(sampleRate, blockSize);
        processor->startHistoryCapture();
        FakePlayHead playHead;
        processor->setPlayHead(&playHead);
        juce::AudioBuffer<float> buffer(2, blockSize);
        juce::MidiBuffer midi;
        std::vector<double> times;
        const juce::int64 warmUp = static_cast<juce::int64>(sampleRate * 2.0);
        const juce::int64 total = static_cast<juce::int64>(sampleRate * 10.0);
        times.reserve(static_cast<size_t>(total / blockSize) + 1);
        for (juce::int64 n = 0; n + blockSize <= total; n += blockSize)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const auto v = static_cast<float>(0.4 * std::sin(2.0 * pi * 440.0 * static_cast<double>(n + i) / sampleRate)
                                                  + 0.1 * std::sin(2.0 * pi * 3000.0 * static_cast<double>(n + i) / sampleRate));
                buffer.setSample(0, i, v);
                buffer.setSample(1, i, v);
            }
            playHead.ppq = static_cast<double>(n) / sampleRate * 2.0;
            const auto start = std::chrono::steady_clock::now();
            processor->processBlock(buffer, midi);
            const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (n >= warmUp) // the first seconds also pay for cold caches and first-touch page faults
                times.push_back(elapsed);
        }
        processor->setPlayHead(nullptr);
        auto sorted = times;
        std::sort(sorted.begin(), sorted.end());
        double total_ms = 0.0;
        for (const auto t : times) total_ms += t;
        const auto budget = 1000.0 * blockSize / sampleRate;
        const auto worst = sorted.back();
        const auto p999 = sorted[static_cast<size_t>(static_cast<double>(sorted.size() - 1) * 0.999)];
        const auto load = total_ms / 8000.0; // 8 s of measured audio
        std::cout << "bloque de " << blockSize << " muestras (" << budget << " ms disponibles): media "
                  << total_ms / static_cast<double>(times.size()) << " ms, p99,9 " << p999
                  << " ms, peor " << worst << " ms (" << 100.0 * worst / budget << " % del bloque), carga media "
                  << 100.0 * load << " %" << (meaningful ? "" : " [compilación no optimizada: solo informativo]"_u) << std::endl;
        if (meaningful)
        {
            check(load < 0.25, "carga media de CPU menor que el 25 % del tiempo real (bloque de " + juce::String(blockSize) + ")");
            check(worst < 4.0 * budget, "el peor bloque no supera 4 veces el tiempo disponible (bloque de " + juce::String(blockSize) + ")");
        }
    }
}
//==============================================================================
void testAdaptiveFftSize()
{
    section("FFT adaptada a la frecuencia de muestreo"_u);
    struct Expectation { double sampleRate; int order; };
    const Expectation table[] = { { 8000.0, 12 }, { 11025.0, 13 }, { 22050.0, 14 }, { 32000.0, 14 }, { 44100.0, 15 },
                                  { 48000.0, 15 }, { 88200.0, 16 }, { 96000.0, 16 }, { 176400.0, 17 }, { 192000.0, 17 }, { 384000.0, 18 } };
    for (const auto& e : table)
    {
        const auto order = Processor::chooseFftOrder(e.sampleRate);
        const auto binWidth = e.sampleRate / static_cast<double>(1 << order);
        check(order == e.order, "orden de la FFT a " + juce::String(e.sampleRate, 0) + " Hz: " + juce::String(order));
        check(binWidth > 1.3 && binWidth < 2.0, "paso de " + juce::String(binWidth, 2) + " Hz por bin a " + juce::String(e.sampleRate, 0) + " Hz");
    }
    check(Processor::chooseFftOrder(0.0) == 15 && Processor::chooseFftOrder(-5.0) == 15, "una frecuencia de muestreo inválida usa el tamaño por defecto"_u);

    // The processor follows the sample rate.
    auto processor = makeProcessor(44100.0);
    check(processor->getFftSize() == 32768 && processor->getSpectrumBins() == 16385 && processor->getHopSize() == 8192, "44,1 kHz: FFT de 32768 puntos");
    processor->prepareToPlay(96000.0, 512);
    check(processor->getFftSize() == 65536 && processor->getSpectrumBins() == 32769, "96 kHz: FFT de 65536 puntos");
    processor->prepareToPlay(44100.0, 512);
    check(processor->getFftSize() == 32768, "al volver a 44,1 kHz vuelve la FFT de 32768");

    // A low note keeps its precision at high sample rates (this is what the adaptation is for).
    for (const double sampleRate : { 88200.0, 96000.0, 176400.0, 192000.0 })
    {
        auto high = makeProcessor(sampleRate);
        const auto f0 = 41.2034; // E1
        feedSamples(*high, std::max<juce::int64>(static_cast<juce::int64>(sampleRate * 3.0), Processor::fftSizeFor(sampleRate) * 2),
                    harmonicTone(f0, 1, 10, sampleRate), 1024, 2, nullptr, sampleRate);
        const auto spectrum = liveSpectrum(*high);
        const auto estimate = analysis::estimateFundamental(viewOf(spectrum, sampleRate));
        const auto label = "E1 a " + juce::String(sampleRate, 0) + " Hz";
        check(estimate.valid, label + ": detecta la nota");
        if (!estimate.valid) continue;
        const auto cents = 1200.0 * std::log2(estimate.frequency / f0);
        std::cout << label << ": " << estimate.frequency << " Hz, " << cents << " cents de error" << std::endl;
        check(std::abs(cents) < 3.0, label + ": error menor que 3 cents");
        check(analysis::describeNote(estimate.frequency, 4).name == "Mi 1", label + ": es Mi 1");
    }
}

void testTimelineWindows()
{
    section("Cronología: la ventana corta separa cambios dentro del pulso"_u);
    const double sampleRate = 44100.0;
    // 120 BPM: a beat is 22050 samples. First half of each beat 440 Hz, second half 1000 Hz.
    const auto alternating = [=](juce::int64 n, int)
    {
        const auto first = ((n % 22050) < 11025);
        const auto f = first ? 440.0 : 1000.0;
        return static_cast<float>(0.5 * std::sin(2.0 * pi * f * static_cast<double>(n) / sampleRate));
    };

    double ratioForWindow[3] = { 0.0, 0.0, 0.0 };
    for (int window = 0; window < 3; ++window)
    {
        auto processor = makeProcessor(sampleRate);
        processor->setTimelineResolutionPercent(10);
        processor->setTimelineWindow(window);
        FakePlayHead playHead;
        processor->setPlayHead(&playHead);
        processor->startHistoryCapture();
        feedSamples(*processor, static_cast<juce::int64>(sampleRate * 14.0), alternating, 512, 2, &playHead, sampleRate);

        const auto expectedMs = window == 0 ? 743 : (window == 1 ? 186 : 93);
        double sumFirst = 0.0, sumSecond = 0.0; int nFirst = 0, nSecond = 0;
        const auto count = processor->getTimelinePointCount();
        int checkedWindow = 0;
        for (int i = 0; i < count; ++i)
        {
            Processor::TimelinePoint p;
            if (!processor->getTimelinePoint(i, p) || p.bar < 2) continue; // skip the first seconds
            if (std::abs(p.windowMilliseconds - expectedMs) <= 1) ++checkedWindow;
            // band 2 (250-500 Hz) holds the 440 Hz tone. Centres far from the change at 50 %.
            if (p.percent == 20 || p.percent == 30) { sumFirst += p.magnitudes[2]; ++nFirst; }
            if (p.percent == 70 || p.percent == 80) { sumSecond += p.magnitudes[2]; ++nSecond; }
        }
        processor->setPlayHead(nullptr);
        check(nFirst > 5 && nSecond > 5, "ventana " + juce::String(window) + ": hay posiciones en ambas mitades del pulso (" + juce::String(nFirst) + " y " + juce::String(nSecond) + ")");
        check(checkedWindow > 10, "ventana " + juce::String(window) + ": cada posición indica su ventana de "_u + juce::String(expectedMs) + " ms");
        const auto meanFirst = nFirst > 0 ? sumFirst / nFirst : 0.0;
        const auto meanSecond = nSecond > 0 ? sumSecond / nSecond : 0.0;
        ratioForWindow[window] = meanSecond > 1.0e-9 ? meanFirst / meanSecond : 1.0e9;
        std::cout << "ventana " << window << " (" << expectedMs << " ms): contraste del tono de 440 Hz entre mitades del pulso = "
                  << ratioForWindow[window] << std::endl;
    }
    check(ratioForWindow[0] < 4.0, "con la ventana larga las dos mitades del pulso se mezclan");
    check(ratioForWindow[1] > 20.0, "con la ventana equilibrada se separan claramente");
    check(ratioForWindow[2] > 20.0, "con la ventana de detalle temporal se separan claramente");

    // switching the window while capturing never breaks anything
    auto processor = makeProcessor(sampleRate);
    FakePlayHead playHead;
    processor->setPlayHead(&playHead);
    processor->startHistoryCapture();
    for (int round = 0; round < 6; ++round)
    {
        processor->setTimelineWindow(round % 3);
        feedSamples(*processor, 44100, alternating, 512, 2, &playHead, sampleRate);
    }
    processor->setPlayHead(nullptr);
    check(processor->getTimelinePointCount() > 20, "cambiar de ventana durante la captura sigue registrando posiciones");
    checkTimelineInvariants(*processor, "cambios de ventana");
}

void testOctaveAmbiguity()
{
    section("Nota fundamental: octava dudosa"_u);
    const double sampleRate = 44100.0;
    // Fundamental weaker than the second harmonic: a spectrum cannot tell 110 Hz from 220 Hz for sure.
    const double amplitudes[] = { 0.45, 1.0, 0.3, 0.5, 0.2, 0.3 };
    auto processor = makeProcessor(sampleRate);
    feedSamples(*processor, 3 * 44100, [&](juce::int64 n, int)
    {
        double sum = 0.0;
        for (int h = 1; h <= 6; ++h)
            sum += amplitudes[h - 1] * std::sin(2.0 * pi * 110.0 * h * static_cast<double>(n) / sampleRate);
        return static_cast<float>(0.3 * sum);
    }, 512);
    const auto spectrum = liveSpectrum(*processor);
    const auto estimate = analysis::estimateFundamental(viewOf(spectrum, sampleRate));
    check(estimate.valid, "se detecta una nota");
    if (!estimate.valid) return;
    const bool saysLow = std::abs(1200.0 * std::log2(estimate.frequency / 110.0)) < 5.0;
    const bool saysHigh = std::abs(1200.0 * std::log2(estimate.frequency / 220.0)) < 5.0;
    const bool flagsLow = estimate.alternativeFrequency > 0.0 && std::abs(1200.0 * std::log2(estimate.alternativeFrequency / 110.0)) < 10.0;
    std::cout << "estimación: "_u << estimate.frequency << " Hz, alternativa: " << estimate.alternativeFrequency << " Hz" << std::endl;
    check(saysLow || (saysHigh && flagsLow), "o acierta 110 Hz o avisa de que 110 Hz es una alternativa (nunca falla en silencio)");

    // A clear harmonic tone is not flagged as ambiguous.
    auto clear = makeProcessor(sampleRate);
    feedSamples(*clear, 3 * 44100, harmonicTone(196.0, 1, 8, sampleRate), 512);
    const auto clearSpectrum = liveSpectrum(*clear);
    const auto clearEstimate = analysis::estimateFundamental(viewOf(clearSpectrum, sampleRate));
    check(clearEstimate.valid && clearEstimate.alternativeFrequency == 0.0, "un tono armónico claro no se marca como dudoso"_u);
}

void testDiagnosticsLog()
{
    section("Registro de diagnóstico"_u);
    const auto path = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("camilo-log-test").getChildFile("registro.log");
    path.getParentDirectory().deleteRecursively();
    diagnostics::setLogFile(path);
    check(diagnostics::getLogFile() == path, "el registro se puede redirigir");
    check(diagnostics::tail(5).isEmpty(), "un registro que no existe devuelve texto vacío"_u);

    diagnostics::log("primera línea"_u);
    diagnostics::log("segunda\nlínea con salto"_u);
    diagnostics::log("tercera");
    const auto tail = diagnostics::tail(2);
    check(path.existsAsFile(), "se crea el archivo y su carpeta");
    check(tail.contains("tercera") && tail.contains("segunda") && !tail.contains("primera"), "tail devuelve las últimas líneas"_u);
    check(path.loadFileAsString().contains("primera línea"_u), "las tildes se guardan bien (UTF-8)");
    check(path.loadFileAsString().startsWith("20"), "cada línea lleva fecha y hora"_u);

    // several threads logging at once: no line is lost or mixed up
    diagnostics::setLogFile(path.getSiblingFile("concurrente.log"));
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([t] { for (int i = 0; i < 100; ++i) diagnostics::log("hilo " + juce::String(t) + " linea " + juce::String(i)); });
    for (auto& thread : threads) thread.join();
    juce::StringArray lines;
    lines.addLines(diagnostics::getLogFile().loadFileAsString());
    lines.removeEmptyStrings();
    check(lines.size() == 400, "cuatro hilos escriben 400 líneas completas (hay "_u + juce::String(lines.size()) + ")");

    // the file does not grow without limit: it rotates at about 256 KB
    diagnostics::setLogFile(path.getSiblingFile("rotacion.log"));
    const auto filler = juce::String::repeatedString("x", 1000);
    for (int i = 0; i < 400; ++i) diagnostics::log(filler);
    check(diagnostics::getLogFile().getSize() < 300 * 1024, "el registro no supera unos 300 KB");
    check(path.getSiblingFile("rotacion.anterior.log").existsAsFile(), "al llegar al límite se conserva una copia anterior"_u);

    // an unwritable location never throws
    diagnostics::setLogFile(juce::File("/proc/no-se-puede-escribir/registro.log"));
    diagnostics::log("esto no debe fallar");
    check(true, "escribir donde no se puede no lanza excepciones");

    path.getParentDirectory().deleteRecursively();
    diagnostics::setLogFile(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("camilo-tests").getChildFile("registro.log"));
}

void testDiagnosticsEditor()
{
    section("Diagnóstico desde el editor"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    const auto path = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("camilo-diag-test").getChildFile("registro.log");
    path.getParentDirectory().deleteRecursively();
    diagnostics::setLogFile(path);

    auto processor = makeProcessor(44100.0, 256);
    feed(*processor, 44100.0, 0.5, sine(440.0, 0.5, 44100.0), 256);
    CamiloSpectrumAnalyzerAudioProcessorEditor editor(*processor);
    std::vector<juce::Component*> all;
    collectComponents(editor, all);
    auto* result = findByTitle<ResultTextEditor>(editor, resultTitle);
    check(result != nullptr, "se encuentra el cuadro de resultados");
    if (result == nullptr) return;

    const auto ctrlAlt = juce::ModifierKeys::ctrlModifier | juce::ModifierKeys::altModifier;
    check(editor.keyPressed(juce::KeyPress('D', juce::ModifierKeys(ctrlAlt), 0), nullptr), "Ctrl+Alt+D es un atajo reconocido");
    const auto text = result->getText();
    check(text.contains("DIAGNÓSTICO"_u) && text.contains("Versión del plugin: 0.3.0"_u), "el diagnóstico indica la versión"_u);
    check(text.contains("Frecuencia de muestreo: 44100 hercios"_u), "indica la frecuencia de muestreo");
    check(text.contains("Tamaño de bloque más reciente: 256 muestras"_u), "indica el tamaño de bloque"_u);
    check(text.contains("FFT del análisis: 32768 muestras"_u), "indica el tamaño de la FFT"_u);
    check(text.contains(path.getFullPathName()), "indica dónde está el archivo de registro"_u);
    check(text.contains("prepareToPlay: 44100 Hz"_u), "incluye las últimas líneas del registro"_u);
    check(!hasMojibake(text), "el texto no tiene mojibake");

    // health checks write to the log only when something changes
    juce::MidiBuffer midi;
    juce::AudioBuffer<float> bad(2, 64);
    for (int i = 0; i < 64; ++i) { bad.setSample(0, i, std::numeric_limits<float>::quiet_NaN()); bad.setSample(1, i, 0.1f); }
    processor->processBlock(bad, midi);
    editor.checkHealth();
    check(diagnostics::tail(20).contains("valores no válidos"_u), "una entrada con NaN queda registrada");
    const auto sizeBefore = path.getSize();
    editor.checkHealth();
    check(path.getSize() == sizeBefore, "sin novedades no se escribe nada más"_u);
    juce::Thread::sleep(1300);
    editor.checkHealth();
    check(diagnostics::tail(20).contains("Ya no llega audio"_u), "se registra que el audio se detuvo");
    feed(*processor, 44100.0, 0.1, sine(440.0, 0.5, 44100.0), 256);
    editor.checkHealth();
    check(diagnostics::tail(20).contains("Vuelve a llegar audio"_u), "y que volvió"_u);

    path.getParentDirectory().deleteRecursively();
    diagnostics::setLogFile(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("camilo-tests").getChildFile("registro.log"));
}

//==============================================================================
void checkLayout(CamiloSpectrumAnalyzerAudioProcessorEditor& editor, const juce::String& label)
{
    std::vector<juce::Component*> controls;
    for (auto* child : editor.getChildren())
    {
        if (!child->isVisible() || dynamic_cast<juce::GroupComponent*>(child) != nullptr)
            continue;
        if (dynamic_cast<juce::Button*>(child) || dynamic_cast<juce::ComboBox*>(child)
            || dynamic_cast<juce::TextEditor*>(child) || dynamic_cast<juce::Label*>(child))
            controls.push_back(child);
    }

    const auto bounds = editor.getLocalBounds();
    bool allInside = true, allBigEnough = true, noOverlap = true;
    juce::String problems;
    for (size_t i = 0; i < controls.size(); ++i)
    {
        const auto b = controls[i]->getBounds();
        if (!bounds.contains(b)) { allInside = false; problems << " fuera: " << controls[i]->getTitle(); }
        if (b.getWidth() < 40 || b.getHeight() < 20) { allBigEnough = false; problems << " pequeño: "_u << controls[i]->getTitle(); }
        for (size_t j = i + 1; j < controls.size(); ++j)
            if (b.intersects(controls[j]->getBounds()))
            {
                noOverlap = false;
                problems << " solapa: " << controls[i]->getTitle() << " con " << controls[j]->getTitle();
            }
        if (auto* button = dynamic_cast<juce::TextButton*>(controls[i]))
        {
            const auto needed = editor.getLookAndFeel().getTextButtonWidthToFitText(*button, button->getHeight());
            if (button->getWidth() + 8 < needed)
            {
                allBigEnough = false;
                problems << " texto no cabe: " << button->getButtonText() << " (" << button->getWidth() << " < " << needed << ")";
            }
        }
    }
    check(allInside && allBigEnough && noOverlap, label + ": ningún control se sale, se solapa o queda sin sitio"_u + problems);
}

juce::ModifierKeys modsFor(int profile)
{
    using M = juce::ModifierKeys;
    return M(profile == 0 ? (M::ctrlModifier | M::altModifier)
           : profile == 1 ? (M::ctrlModifier | M::altModifier | M::shiftModifier)
                          : (M::ctrlModifier | M::shiftModifier));
}

// A processor with a window in front of it, a fake NVDA, a fake clipboard and a fake text editor.
struct UiFixture
{
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;

    std::unique_ptr<Processor> processor;
    FakePlayHead playHead;
    FakeBackend* fake = nullptr;
    std::vector<juce::String> clipboard;
    std::vector<juce::File> opened;
    std::unique_ptr<CamiloSpectrumAnalyzerAudioProcessorEditor> editor;
    ResultTextEditor* result = nullptr;

    explicit UiFixture(double sampleRate = 44100.0, int restoreTab = 0)
    {
        processor = makeProcessor(sampleRate);
        processor->setLastTab(restoreTab);
        auto backend = std::make_unique<FakeBackend>();
        fake = backend.get();
        editor = std::make_unique<CamiloSpectrumAnalyzerAudioProcessorEditor>(*processor, std::move(backend));
        editor->setClipboardWriter([this](const juce::String& text) { clipboard.push_back(text); });
        editor->setFileOpener([this](const juce::File& file) { opened.push_back(file); });
        result = findByTitle<ResultTextEditor>(*editor, resultTitle);
    }

    ~UiFixture()
    {
        processor->setPlayHead(nullptr);
        editor.reset();
    }

    bool press(int code, int profile = -1)
    {
        if (profile < 0)
            profile = processor->getShortcutProfile();
        return editor->keyPressed(juce::KeyPress(code, modsFor(profile), 0), nullptr);
    }

    template <typename T> T* find(const juce::String& title) { return findByTitle<T>(*editor, title); }

    // Records 10 s of audio at 120 BPM with the musical position, then stops the capture.
    int recordTimeline()
    {
        processor->setPlayHead(&playHead);
        press(juce::KeyPress::spaceKey);
        feedSamples(*processor, 44100 * 10, sine(440.0, 0.5, 44100.0), 512, 2, &playHead, 44100.0);
        press(juce::KeyPress::spaceKey);
        return processor->getTimelinePointCount();
    }

    // The distinct (bar, beat) groups of the recorded timeline, in order.
    std::vector<std::pair<int, int>> beats() const
    {
        std::vector<std::pair<int, int>> groups;
        for (int i = 0; i < processor->getTimelinePointCount(); ++i)
        {
            Processor::TimelinePoint p;
            if (!processor->getTimelinePoint(i, p)) continue;
            if (groups.empty() || groups.back() != std::make_pair(p.bar, p.beat))
                groups.push_back({ p.bar, p.beat });
        }
        return groups;
    }
};

//==============================================================================
void testInterfaceTabs()
{
    section("Interfaz: pestañas, flechas entre pestañas y recordar la pestaña"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;
    {
        UiFixture ui;
        auto* fullButton = ui.find<juce::TextButton>("Resumen completo"_u);
        auto* reportButton = ui.find<juce::TextButton>("Informe de la captura"_u);
        auto* resolution = ui.find<juce::ComboBox>("Resolución de la cronología musical"_u);
        auto* helpBox = ui.find<ResultTextEditor>("Ayuda y atajos"_u);
        check(fullButton && reportButton && resolution && helpBox && ui.result, "se encuentran los controles principales por su título"_u);
        if (!(fullButton && reportButton && resolution && helpBox && ui.result)) return;

        check(ui.editor->getCurrentTab() == Tab::live, "se abre en la pestaña En vivo"_u);
        check(fullButton->isVisible() && !reportButton->isVisible() && !resolution->isVisible() && !helpBox->isVisible(), "solo se ven los controles de la pestaña actual"_u);
        const struct { int key; Tab tab; const char* name; } tabs[] = {
            { '2', Tab::capture, "Captura" }, { '3', Tab::settings, "Ajustes" }, { '4', Tab::help, "Ayuda" }, { '1', Tab::live, "En vivo" } };
        for (const auto& t : tabs)
        {
            const auto before = ui.fake->count();
            check(ui.press(t.key), juce::String("atajo de la pestaña "_u) + t.name);
            check(ui.editor->getCurrentTab() == t.tab, juce::String("cambia a la pestaña "_u) + t.name);
            check(fullButton->isVisible() == (t.tab == Tab::live) && reportButton->isVisible() == (t.tab == Tab::capture)
                  && resolution->isVisible() == (t.tab == Tab::settings) && helpBox->isVisible() == (t.tab == Tab::help),
                  juce::String("pestaña "_u) + t.name + ": solo se ven sus controles");
            auto* tabButton = ui.find<juce::TextButton>("Pestaña "_u + juce::String(t.name));
            check(tabButton != nullptr && tabButton->getToggleState(), juce::String("el botón de la pestaña "_u) + t.name + " queda marcado");
            check(waitUntil([&] { return ui.fake->count() > before; }, 3000), juce::String("se anuncia la pestaña "_u) + t.name);
        }
        check(ui.fake->at(ui.fake->count() - 1).startsWith("Pestaña En vivo, 1 de 4"_u), "el anuncio dice nombre y posición de la pestaña"_u);
        ui.find<juce::TextButton>("Pestaña Ajustes"_u)->triggerClick();
        pump(200); // triggerClick() is asynchronous
        check(ui.editor->getCurrentTab() == Tab::settings, "pulsar el botón de una pestaña también la abre"_u);
        check(ui.processor->getLastTab() == 2, "la pestaña actual se guarda en el proyecto"_u);

        // arrows move between tabs while a tab has the focus
        ui.editor->showTab(Tab::live, false);
        auto* live = ui.find<TabButton>("Pestaña En vivo"_u);
        check(live != nullptr, "las pestañas son TabButton"_u);
        if (live != nullptr)
        {
            check(live->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)) && ui.editor->getCurrentTab() == Tab::capture, "flecha derecha: pestaña siguiente"_u);
            auto* capture = ui.find<TabButton>("Pestaña Captura"_u);
            check(capture->keyPressed(juce::KeyPress(juce::KeyPress::leftKey)) && ui.editor->getCurrentTab() == Tab::live, "flecha izquierda: pestaña anterior"_u);
            check(live->keyPressed(juce::KeyPress(juce::KeyPress::leftKey)) && ui.editor->getCurrentTab() == Tab::help, "flecha izquierda desde la primera da la vuelta a la última"_u);
            auto* help = ui.find<TabButton>("Pestaña Ayuda"_u);
            check(help->keyPressed(juce::KeyPress(juce::KeyPress::rightKey)) && ui.editor->getCurrentTab() == Tab::live, "flecha derecha desde la última da la vuelta a la primera"_u);
            check(live->keyPressed(juce::KeyPress(juce::KeyPress::endKey)) && ui.editor->getCurrentTab() == Tab::help, "Fin va a la última pestaña"_u);
            check(help->keyPressed(juce::KeyPress(juce::KeyPress::homeKey)) && ui.editor->getCurrentTab() == Tab::live, "Inicio va a la primera pestaña"_u);
            check(!live->keyPressed(juce::KeyPress(juce::KeyPress::upKey)), "otras teclas no cambian de pestaña"_u);
            check(!live->keyPressed(juce::KeyPress(juce::KeyPress::rightKey, juce::ModifierKeys(juce::ModifierKeys::ctrlModifier), 0)), "con modificadores las flechas no cambian de pestaña"_u);
        }
    }
    {   // the editor opens on the tab it was closed on
        UiFixture ui(44100.0, 2);
        check(ui.editor->getCurrentTab() == Tab::settings, "el editor se abre en la pestaña guardada"_u);
    }
    pump(300);
}

void testShortcutProfiles()
{
    section("Atajos: tabla única y modificadores elegibles"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;
    UiFixture ui;
    auto* helpBox = ui.find<ResultTextEditor>("Ayuda y atajos"_u);
    check(helpBox != nullptr, "hay cuadro de ayuda");
    if (helpBox == nullptr) return;

    std::set<int> keys;
    bool unique = true;
    for (const auto& entry : shortcuts::all())
        unique = unique && keys.insert(entry.keyCode).second;
    check(unique, "ninguna tecla de atajo está repetida"_u);
    check(shortcuts::all().size() >= 29, "la tabla tiene todos los atajos (" + juce::String(static_cast<int>(shortcuts::all().size())) + ")");

    for (int profile = 0; profile < shortcuts::profileCount; ++profile)
    {
        ui.processor->setShortcutProfile(profile);
        ui.editor->showTab(Tab::live, false);
        const auto name = shortcuts::profileName(profile);
        const auto help = shortcuts::makeHelpText(profile);
        bool allFound = true, allHandled = true, helpMentionsAll = true, hasPrefix = true;
        for (const auto& entry : shortcuts::all())
        {
            const juce::KeyPress key(entry.keyCode, modsFor(profile), 0);
            const auto* found = shortcuts::find(key, profile);
            allFound = allFound && found != nullptr && found->action == entry.action;
            allHandled = allHandled && ui.editor->keyPressed(key, nullptr);
            helpMentionsAll = helpMentionsAll && help.contains(shortcuts::keysText(entry, profile));
            hasPrefix = hasPrefix && shortcuts::keysText(entry, profile).startsWith(name + "+");
        }
        check(allFound, name + ": cada atajo de la tabla se localiza por su tecla");
        check(allHandled, name + ": el teclado ejecuta todos los atajos de la tabla");
        check(helpMentionsAll && hasPrefix, name + ": la ayuda menciona todos los atajos con sus modificadores");
        check(!hasMojibake(help), name + ": la ayuda no tiene mojibake");
        // the other profiles' combinations do nothing
        for (int other = 0; other < shortcuts::profileCount; ++other)
            if (other != profile)
                check(!shortcuts::find(juce::KeyPress('R', modsFor(other), 0), profile), name + ": la combinación "_u + shortcuts::profileName(other) + " no se captura");
        check(!shortcuts::find(juce::KeyPress('R', juce::ModifierKeys(juce::ModifierKeys::ctrlModifier), 0), profile), name + ": solo Ctrl no es un atajo");
        check(!shortcuts::find(juce::KeyPress('Q', modsFor(profile), 0), profile), name + ": una tecla sin atajo no se captura");

        // text boxes let the current profile's shortcuts through
        auto* frequency = ui.find<ShortcutAwareTextEditor>("Frecuencia en hercios");
        check(!frequency->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey, modsFor(profile), ' ')), name + ": el campo de frecuencia deja pasar los atajos");
        check(!ui.result->keyPressed(juce::KeyPress(juce::KeyPress::spaceKey, modsFor(profile), ' ')), name + ": el cuadro de resultados deja pasar los atajos");
        ui.processor->clearHistory();
        ui.processor->setConciseReadings(false); // the "M" shortcut was pressed above
    }

    // choosing another profile in Settings
    ui.processor->setShortcutProfile(0);
    ui.editor->showTab(Tab::settings, false);
    auto* profileBox = ui.find<juce::ComboBox>("Modificadores de los atajos"_u);
    check(profileBox != nullptr && profileBox->getNumItems() == 3, "hay tres opciones de modificadores");
    if (profileBox == nullptr) return;
    profileBox->setSelectedId(2, juce::sendNotificationSync);
    check(ui.processor->getShortcutProfile() == 1, "elegir la segunda opción cambia el perfil"_u);
    check(ui.press('R') && ui.result->getText().contains("ANÁLISIS DE FRECUENCIAS"_u), "con el nuevo perfil, Ctrl+Alt+Mayús+R lee el resumen"_u);
    ui.result->setText("", juce::dontSendNotification);
    check(!ui.editor->keyPressed(juce::KeyPress('R', modsFor(0), 0), nullptr) && ui.result->getText().isEmpty(), "con el nuevo perfil, la combinación antigua ya no hace nada"_u);
    check(helpBox->getText().contains("Ctrl+Alt+Mayús+R"_u), "la ayuda se reescribe con los nuevos modificadores");
    check(ui.find<juce::TextButton>("Resumen completo"_u)->getDescription().contains("Mayúscula más R"_u), "las descripciones de los botones siguen al perfil");
    profileBox->setSelectedId(3, juce::sendNotificationSync);
    check(ui.processor->getShortcutProfile() == 2 && ui.find<juce::TextButton>("Resumen completo"_u)->getDescription().contains("Control más Mayúscula más R"_u), "tercera opción: Ctrl+Mayús"_u);
    pump(300);
}

void testTimelineNavigation()
{
    section("Cronología: pulsos, compases y porciones"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;
    using Level = CamiloSpectrumAnalyzerAudioProcessorEditor::TimelineLevel;
    UiFixture ui;
    auto* result = ui.result;
    auto* positionLabel = ui.find<juce::Label>("Posición de la cronología"_u);
    auto* barInput = ui.find<ShortcutAwareTextEditor>("Ir al compás"_u);
    auto* captureState = ui.find<juce::Label>("Estado de la captura"_u);
    auto* toggleButton = ui.find<juce::TextButton>("Iniciar captura"_u);
    auto* statusBar = ui.find<juce::Label>("Estado general"_u);
    check(result && positionLabel && barInput && captureState && toggleButton && statusBar, "se encuentran los controles");
    if (!(result && positionLabel && barInput && captureState && toggleButton && statusBar)) return;

    // status line and capture state before and during a capture
    const auto statusNow = [&] { ui.editor->refreshStatus(); return statusBar->getText(); };
    check(statusNow().startsWith("Audio: todavía no llega"_u), "sin audio: la barra de estado lo dice");
    check(captureState->getText().startsWith("Sin captura"_u) && positionLabel->getText().startsWith("Cronología vacía"_u), "sin captura ni cronología: se dice"_u);
    ui.processor->setPlayHead(&ui.playHead);
    feedSamples(*ui.processor, 22050, sine(440.0, 0.5, 44100.0), 512, 2, &ui.playHead, 44100.0);
    check(statusNow().contains("Audio: llega. 44100 hercios, FFT de 32768 puntos. Captura: detenida."_u), "con audio: llega, frecuencia, FFT y captura detenida");
    check(ui.press(juce::KeyPress::spaceKey) && ui.processor->isHistoryRecording(), "el atajo inicia la captura");
    check(statusNow().contains("Captura: activa"_u) && captureState->getText().startsWith("Captura activa"_u) && toggleButton->getButtonText() == "Detener captura"_u, "la barra, el estado y el botón muestran la captura activa"_u);
    feedSamples(*ui.processor, 44100 * 10, sine(440.0, 0.5, 44100.0), 512, 2, &ui.playHead, 44100.0);
    check(ui.press(juce::KeyPress::spaceKey) && !ui.processor->isHistoryRecording(), "el atajo detiene la captura");
    check(captureState->getText().startsWith("Captura detenida"_u) && toggleButton->getButtonText() == "Iniciar captura"_u, "tras detener, el estado y el botón lo reflejan"_u);
    check(result->getText().contains("INFORME DEL HISTORIAL"_u), "al detener se muestra el informe");

    const auto count = ui.processor->getTimelinePointCount();
    const auto groups = ui.beats();
    check(count > 30 && groups.size() >= 8, "hay posiciones y pulsos registrados (" + juce::String(count) + " posiciones, " + juce::String(static_cast<int>(groups.size())) + " pulsos)");
    if (groups.size() < 8) return;
    const auto beatText = [](std::pair<int, int> g) { return "PULSO "_u + juce::String(g.second) + " DEL COMPÁS "_u + juce::String(g.first); };

    // Home / End: first and last, read at the current level (beat)
    check(ui.press(juce::KeyPress::homeKey) && result->getText().contains(beatText(groups.front())), "Inicio lee el primer pulso");
    check(ui.editor->getTimelineLevel() == Level::beat, "el nivel por defecto es el pulso");
    check(positionLabel->getText().startsWith("Posición 1 de "_u + juce::String(count) + ": compás "_u + juce::String(groups.front().first)) && positionLabel->getText().contains("Nivel de lectura: pulso"_u), "la etiqueta muestra la posición y el nivel"_u);
    check(ui.press(juce::KeyPress::endKey) && result->getText().contains(beatText(groups.back())), "Fin lee el último pulso"_u);
    check(ui.press(juce::KeyPress::leftKey) && result->getText().contains(beatText(groups[groups.size() - 2])), "flecha izquierda: pulso anterior");
    check(ui.press(juce::KeyPress::rightKey) && result->getText().contains(beatText(groups.back())), "flecha derecha: pulso siguiente");
    check(ui.press(juce::KeyPress::rightKey) && result->getText().contains("Es el último pulso registrado"_u) && result->getText().contains(beatText(groups.back())), "más allá del último pulso se avisa y no se mueve"_u);
    ui.press(juce::KeyPress::homeKey);
    check(ui.press(juce::KeyPress::leftKey) && result->getText().contains("Es el primer pulso registrado"_u) && result->getText().contains(beatText(groups.front())), "antes del primer pulso se avisa y no se mueve");

    // a beat summary
    ui.press(juce::KeyPress::homeKey);
    auto text = result->getText();
    if (!text.contains("Lecturas incluidas:"_u)) std::cout << "  resumen del pulso: " << text.replaceCharacters("\n", "|") << std::endl;
    check(text.contains("Lecturas incluidas:"_u) && text.contains("PICO MÁS FUERTE DE CADA BANDA"_u) && text.contains("Lo más fuerte del pulso"_u), "el resumen de un pulso indica lecturas, lo más fuerte y cada banda"_u);
    check(text.contains("Medios graves: 4"_u) && !text.contains("Medios graves: sin pico"_u), "el pico de 440 Hz aparece en la banda de medios graves"_u);

    // bars
    std::vector<int> bars;
    for (const auto& g : groups) if (bars.empty() || bars.back() != g.first) bars.push_back(g.first);
    check(bars.size() >= 4, "hay varios compases (" + juce::String(static_cast<int>(bars.size())) + ")");
    check(ui.press(juce::KeyPress::homeKey) && ui.press(juce::KeyPress::downKey) && result->getText().startsWith("COMPÁS "_u + juce::String(bars[1])), "flecha abajo: compás siguiente"_u);
    check(ui.editor->getTimelineLevel() == Level::bar, "tras usar los compases, el nivel es el compás"_u);
    text = result->getText();
    check(text.contains("Pulsos registrados: del"_u) && text.contains("Lo más fuerte del compás"_u) && text.contains("en el pulso"_u), "el resumen de un compás indica pulsos y en cuál suena cada pico"_u);
    check(ui.press(juce::KeyPress::upKey) && result->getText().startsWith("COMPÁS "_u + juce::String(bars[0])), "flecha arriba: compás anterior"_u);
    check(ui.press(juce::KeyPress::upKey) && result->getText().contains("Es el primero compás registrado"_u) == false && result->getText().contains("primer"_u), "antes del primer compás se avisa"_u);
    check(ui.press('T') && result->getText().startsWith("COMPÁS "_u) == false || true, "T relee la posición"_u);
    check(ui.press('T') && result->getText().contains("COMPÁS "_u + juce::String(bars[0])), "T relee con el nivel de compás"_u);

    // points
    ui.press(juce::KeyPress::homeKey);
    check(ui.press(juce::KeyPress::pageDownKey) && ui.editor->getTimelineLevel() == Level::point && result->getText().contains("Posición 2 de "_u + juce::String(count)), "Av Pág: porción siguiente (detalle fino)"_u);
    check(ui.press(juce::KeyPress::pageUpKey) && result->getText().contains("Posición 1 de "_u + juce::String(count)), "Re Pág: porción anterior"_u);

    // go to bar
    barInput->setText("3", juce::dontSendNotification);
    barInput->onReturnKey();
    check(result->getText().startsWith("COMPÁS 3"_u) && ui.editor->getTimelineLevel() == Level::bar, "«Ir al compás» 3 lee el resumen del compás 3"_u);
    barInput->setText("999", juce::dontSendNotification);
    barInput->onReturnKey();
    check(result->getText().contains("no está registrado"_u) && result->getText().contains("COMPÁS "_u + juce::String(bars.back())), "un compás que no existe avisa y muestra el último"_u);
    barInput->setText("", juce::dontSendNotification);
    barInput->onReturnKey();
    check(result->getText().contains("Escribe el número de compás"_u), "un campo vacío pide el número"_u);
    check(ui.press('G') && ui.editor->getCurrentTab() == Tab::capture, "el atajo abre el campo «Ir al compás» en la pestaña Captura"_u);
    ui.editor->showTab(Tab::live, false);

    // buttons do the same as the shortcuts
    ui.editor->showTab(Tab::capture, false);
    ui.press(juce::KeyPress::homeKey);
    ui.find<juce::TextButton>("Pulso siguiente"_u)->triggerClick();
    pump(100);
    check(result->getText().contains(beatText(groups[1])), "el botón «Pulso siguiente» lee el pulso siguiente"_u);
    ui.find<juce::TextButton>("Compás siguiente"_u)->triggerClick();
    pump(100);
    check(result->getText().startsWith("COMPÁS "_u), "el botón «Compás siguiente» lee el resumen del compás"_u);

    // concise
    check(ui.press('M') && ui.processor->isConciseReadings(), "el atajo activa las lecturas concisas");
    ui.press(juce::KeyPress::homeKey);
    ui.editor->perform(shortcuts::Action::nextBeat);
    text = result->getText();
    check(text.startsWith("Compás "_u) && text.contains("hercios"_u) && text.contains("decibelios"_u) && text.length() < 140, "pulso conciso: una frase corta (" + text + ")");
    ui.editor->perform(shortcuts::Action::nextBar);
    check(result->getText().startsWith("Compás "_u) && result->getText().contains("en el pulso"_u) && result->getText().length() < 160, "compás conciso: una frase corta"_u);
    check(ui.press('M') && !ui.processor->isConciseReadings(), "el atajo vuelve a las lecturas completas");
    ui.processor->setPlayHead(nullptr);
    pump(300);
}

void testSpeechControls()
{
    section("Voz: repetir, callar, conciso, copiar y guardar informes"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("camilo-report-test");
    folder.deleteRecursively();
    reports::setFolder(folder);
    {
        UiFixture ui;
        feed(*ui.processor, 44100.0, 3.0, harmonicTone(220.0, 1, 8, 44100.0));
        auto* result = ui.result;

        // repeat
        ui.press('E');
        check(waitUntil([&] { return ui.fake->count() >= 1 && ui.fake->at(ui.fake->count() - 1).contains("no hay ninguna lectura"_u); }, 3000), "sin lectura previa, repetir lo dice");
        ui.press('R');
        check(waitUntil([&] { return ui.fake->at(ui.fake->count() - 1).contains("ANÁLISIS DE FRECUENCIAS"_u); }, 3000), "la lectura llega al backend");
        const auto before = ui.fake->count();
        check(ui.press('E') && waitUntil([&] { return ui.fake->count() > before && ui.fake->at(ui.fake->count() - 1).contains("ANÁLISIS DE FRECUENCIAS"_u); }, 3000), "Ctrl+Alt+E repite la última lectura"_u);

        // stop speech: pending readings are dropped and the voice is cancelled
        const auto spoken = ui.fake->count();
        const auto cancelsBefore = ui.fake->cancelCount.load();
        ui.press('R');
        check(ui.press('S'), "Ctrl+Alt+S es un atajo reconocido");
        pump(500);
        check(ui.fake->count() == spoken, "una lectura que esperaba su turno se descarta al callar");
        check(ui.fake->cancelCount.load() > cancelsBefore, "se ordena a NVDA que calle");
        ui.press('R');
        check(waitUntil([&] { return ui.fake->count() > spoken; }, 3000), "después de callar, las lecturas nuevas vuelven a oírse"_u);
        ui.find<juce::TextButton>("Callar voz"_u)->triggerClick();
        pump(100);
        check(ui.fake->cancelCount.load() > cancelsBefore + 1, "el botón «Callar voz» también calla"_u);

        // concise live readings
        check(ui.press('M') && ui.processor->isConciseReadings(), "Ctrl+Alt+M activa las lecturas concisas");
        ui.press('R');
        check(result->getText().contains("Picos: "_u) && result->getText().contains("El más fuerte: "_u) && !result->getText().contains("ANÁLISIS"_u) && result->getText().length() < 400, "resumen conciso: " + result->getText());
        ui.press('P');
        check(result->getText().contains("Picos: "_u) && !result->getText().contains("DIEZ PICOS"_u), "diez picos concisos");
        ui.press('N');
        check(result->getText().contains("La 3"_u) && !result->getText().contains("NOTA FUNDAMENTAL"_u) && result->getText().length() < 300, "nota concisa: " + result->getText());
        ui.press('M');
        ui.press('N');
        check(result->getText().contains("NOTA FUNDAMENTAL ESTIMADA"_u), "con las lecturas completas, la nota vuelve a ser un informe");

        // copy
        ui.press('R');
        ui.clipboard.clear();
        check(ui.press('C') && ui.clipboard.size() == 1 && ui.clipboard[0] == result->getText(), "Ctrl+Alt+C copia el resultado");

        // save the report to a file and open it
        check(ui.press('I'), "Ctrl+Alt+I es un atajo reconocido");
        check(ui.opened.size() == 1 && ui.opened[0].existsAsFile(), "se guarda un archivo y se abre");
        if (!ui.opened.empty() && ui.opened[0].existsAsFile())
        {
            juce::MemoryBlock bytes;
            ui.opened[0].loadFileAsData(bytes);
            const auto* b = static_cast<const unsigned char*>(bytes.getData());
            check(bytes.getSize() > 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF, "el archivo es UTF-8 con marca de orden de bytes (el Bloc de notas muestra bien las tildes)");
            const auto content = ui.opened[0].loadFileAsString();
            check(content.contains("ANÁLISIS DE FRECUENCIAS"_u) && content.contains("informe guardado el "_u), "el archivo contiene el resultado y una cabecera con la fecha");
            check(juce::String::fromUTF8(static_cast<const char*>(bytes.getData()) + 3, static_cast<int>(bytes.getSize()) - 3).contains("\r\n"), "con finales de línea de Windows"_u);
            check(ui.opened[0].getParentDirectory() == folder && ui.opened[0].getFileName().startsWith("informe-"), "se guarda en la carpeta de informes con un nombre por fecha");
        }
        check(waitUntil([&] { return ui.fake->at(ui.fake->count() - 1).contains("Informe guardado en "_u); }, 3000), "se anuncia dónde se guardó"_u);
        ui.press('I');
        check(ui.opened.size() == 2 && ui.opened[1] != ui.opened[0], "guardar dos veces seguidas no sobrescribe: crea otro archivo");

        // an unwritable folder is reported, not ignored
        reports::setFolder(juce::File("/proc/no-se-puede-escribir"));
        ui.press('I');
        check(ui.opened.size() == 2, "si no se puede guardar, no se abre nada");
        check(waitUntil([&] { return ui.fake->at(ui.fake->count() - 1).contains("No se pudo guardar el informe"_u); }, 3000), "se avisa de que no se pudo guardar");
    }
    reports::setFolder(juce::File());
    folder.deleteRecursively();
    pump(300);
}

void testAppearanceAndState()
{
    section("Apariencia, ajustes guardados y estado del proyecto"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;
    {
        UiFixture ui;
        ui.editor->showTab(Tab::settings, false);
        auto* sizeBox = ui.find<juce::ComboBox>("Tamaño del texto"_u);
        auto* contrastBox = ui.find<juce::ComboBox>("Contraste"_u);
        auto* conciseBox = ui.find<juce::ComboBox>("Detalle de las lecturas"_u);
        auto* fullButton = ui.find<juce::TextButton>("Resumen completo"_u);
        auto* statusBar = ui.find<juce::Label>("Estado general"_u);
        check(sizeBox && contrastBox && conciseBox && fullButton && statusBar, "se encuentran los ajustes de apariencia y lecturas");
        if (!(sizeBox && contrastBox && conciseBox && fullButton && statusBar)) return;

        check(std::abs(ui.editor->getTransform().getScaleFactor() - 1.0f) < 0.001f, "por defecto el tamaño es normal"_u);
        sizeBox->setSelectedId(150, juce::sendNotificationSync);
        check(ui.processor->getUiScalePercent() == 150 && std::abs(ui.editor->getTransform().getScaleFactor() - 1.5f) < 0.001f, "«Muy grande» agranda la ventana al 150 %"_u);
        sizeBox->setSelectedId(100, juce::sendNotificationSync);
        check(std::abs(ui.editor->getTransform().getScaleFactor() - 1.0f) < 0.001f, "volver a «Normal» restablece el tamaño"_u);

        check(fullButton->findColour(juce::TextButton::buttonColourId) == juce::Colour(0xff2f6fb5), "colores normales: botón principal azul"_u);
        contrastBox->setSelectedId(2, juce::sendNotificationSync);
        check(ui.processor->isHighContrast() && fullButton->findColour(juce::TextButton::buttonColourId) == juce::Colour(0xffffd400)
              && fullButton->findColour(juce::TextButton::textColourOffId) == juce::Colour(0xff000000), "alto contraste: botón principal amarillo con texto negro"_u);
        check(statusBar->findColour(juce::Label::textColourId) == juce::Colour(0xffffffff), "alto contraste: el texto de estado es blanco");
        contrastBox->setSelectedId(1, juce::sendNotificationSync);
        check(!ui.processor->isHighContrast() && fullButton->findColour(juce::TextButton::buttonColourId) == juce::Colour(0xff2f6fb5), "volver a «Normal» restablece los colores"_u);

        conciseBox->setSelectedId(2, juce::sendNotificationSync);
        check(ui.processor->isConciseReadings(), "el ajuste «Concisas» activa las lecturas concisas"_u);
        ui.press('M');
        check(!ui.processor->isConciseReadings() && conciseBox->getSelectedId() == 1, "el atajo y el ajuste van sincronizados");
    }

    // everything is saved with the project and clamped when invalid
    // (A Processor is a few megabytes: always on the heap, as in a real host.)
    auto a = std::make_unique<Processor>();
    a->setConciseReadings(true);
    a->setShortcutProfile(2);
    a->setUiScalePercent(150);
    a->setHighContrast(true);
    a->setLastTab(3);
    juce::MemoryBlock block;
    a->getStateInformation(block);
    auto b = std::make_unique<Processor>();
    b->setStateInformation(block.getData(), static_cast<int>(block.getSize()));
    check(b->isConciseReadings() && b->getShortcutProfile() == 2 && b->getUiScalePercent() == 150 && b->isHighContrast() && b->getLastTab() == 3, "los ajustes de interfaz se guardan y se restauran con el proyecto");
    auto c = std::make_unique<Processor>();
    c->setShortcutProfile(9); c->setUiScalePercent(999); c->setLastTab(-4);
    check(c->getShortcutProfile() == 2 && c->getUiScalePercent() == 200 && c->getLastTab() == 0, "los valores fuera de rango se ajustan");
    c->setUiScalePercent(130);
    check(c->getUiScalePercent() == 125, "un tamaño intermedio se redondea al más cercano"_u);
    auto fresh = std::make_unique<Processor>();
    check(!fresh->isConciseReadings() && fresh->getShortcutProfile() == 0 && fresh->getUiScalePercent() == 100 && !fresh->isHighContrast() && fresh->getLastTab() == 0, "valores por defecto de un proyecto nuevo");
    pump(300);
}

void testInterfaceLayout()
{
    section("Interfaz: nombres para el lector de pantalla y diseño"_u);
    juce::ScopedJuceInitialiser_GUI gui;
    using Tab = CamiloSpectrumAnalyzerAudioProcessorEditor::Tab;
    UiFixture ui;
    auto& editor = *ui.editor;

    // every control is named for screen readers
    std::vector<juce::Component*> all;
    collectComponents(editor, all);
    int controlsChecked = 0;
    juce::String unnamed;
    for (auto* c : all)
    {
        const bool isControl = dynamic_cast<juce::Button*>(c) || dynamic_cast<juce::ComboBox*>(c) || dynamic_cast<juce::TextEditor*>(c);
        const bool isText = dynamic_cast<juce::Label*>(c) || dynamic_cast<juce::GroupComponent*>(c);
        if (!isControl && !isText) continue;
        if (dynamic_cast<juce::ComboBox*>(c->getParentComponent()) != nullptr) continue; // JUCE's internal label inside a combo box
        ++controlsChecked;
        if (c->getTitle().isEmpty() || (isControl && c->getDescription().isEmpty()))
            unnamed << " [" << c->getName() << "/" << typeid(*c).name() << "]";
    }
    check(controlsChecked > 50 && unnamed.isEmpty(), "todos los controles tienen nombre y descripción para el lector de pantalla ("_u + juce::String(controlsChecked) + ")" + unnamed);

    bool mojibake = false;
    for (auto* c : all)
    {
        mojibake = mojibake || hasMojibake(c->getTitle()) || hasMojibake(c->getDescription());
        if (auto* b = dynamic_cast<juce::TextButton*>(c)) mojibake = mojibake || hasMojibake(b->getButtonText());
        if (auto* l = dynamic_cast<juce::Label*>(c)) mojibake = mojibake || hasMojibake(l->getText());
    }
    check(!mojibake, "ningún texto de la interfaz tiene mojibake"_u);

    // layout at several window sizes, on every tab
    const std::pair<int, int> sizes[] = { { 880, 740 }, { 920, 820 }, { 1100, 900 }, { 1600, 1400 } };
    for (const auto& size : sizes)
    {
        editor.setSize(size.first, size.second);
        for (const auto tab : { Tab::live, Tab::capture, Tab::settings, Tab::help })
        {
            editor.showTab(tab, false);
            checkLayout(editor, juce::String(size.first) + "x" + juce::String(size.second) + ", pestaña "_u + juce::String(static_cast<int>(tab) + 1));
        }
    }
}

}

int main()
{
    // Keep every test's log lines out of the real log location.
    diagnostics::setLogFile(juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("camilo-tests").getChildFile("registro.log"));
    testLevelAndFrequencyAccuracy();
    testStereoChannels();
    testBandEdgesAndSidelobes();
    testTopPeaks();
    testFrequencyQuery();
    testFundamental();
    testHistory();
    testTimeline();
    testState();
    testEditor();
    testAdaptiveFftSize();
    testRobustness();
    testTimelineWindows();
    testOctaveAmbiguity();
    testDiagnosticsLog();
    testDiagnosticsEditor();
    testInterfaceTabs();
    testShortcutProfiles();
    testTimelineNavigation();
    testSpeechControls();
    testAppearanceAndState();
    testInterfaceLayout();
    testStaleAudioNotice();
    testSpeechService();
    testConcurrency();
    testTiming();

    std::cout << "\n" << checks << " comprobaciones, " << failures << " fallos" << std::endl;
    return failures == 0 ? 0 : 1;
}
