// Unit tests for the Camilo Spectrum Analyzer analysis code, processor and editor.
// They need no audio device and no host. Exit code 0 means every check passed.
#include <JuceHeader.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/SpectrumAnalysis.h"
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
    std::vector<float> spectrum(Processor::spectrumBins);
    for (int bin = 0; bin < Processor::spectrumBins; ++bin)
        spectrum[static_cast<size_t>(bin)] = processor.getMagnitude(bin);
    return spectrum;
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

//==============================================================================
void testLevelAndFrequencyAccuracy()
{
    section("Frecuencia y nivel de tonos fuera de bin (44,1, 48 y 96 kHz)");
    double worstFrequencyBins = 0.0, worstLevelDb = 0.0;
    for (const double sampleRate : { 44100.0, 48000.0, 96000.0 })
    {
        const auto binWidth = analysis::binWidthFor(sampleRate);
        for (const double fraction : { 0.0, 0.25, 0.5, 0.75 })
        {
            const auto frequency = (std::floor(1000.0 / binWidth) + fraction) * binWidth;
            auto processor = makeProcessor(sampleRate);
            feed(*processor, sampleRate, 3.0, sine(frequency, 0.5, sampleRate));
            const auto spectrum = liveSpectrum(*processor);
            const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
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
        const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, low, high);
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
    const auto low = analysis::findBandPeak(spectrum.data(), sampleRate, 250.0, 500.0);
    const auto high = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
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
    const auto sub = analysis::findBandPeak(spectrum.data(), sampleRate, 20.0, 60.0);
    const auto low = analysis::findBandPeak(spectrum.data(), sampleRate, 60.0, 250.0);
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
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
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
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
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
        const auto peaks = analysis::findTopPeaks(spectrum.data(), sampleRate);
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
    const auto level = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(spectrum.data(), sampleRate, frequency));
    std::cout << "nivel pedido en la frecuencia exacta: " << level << " dBFS" << std::endl;
    check(std::abs(level - (-6.02)) < 0.5, "nivel en la frecuencia exacta cerca de -6 dBFS");
    const auto far = analysis::magnitudeToDb(analysis::magnitudeAtFrequency(spectrum.data(), sampleRate, frequency + 60.0));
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
            const auto estimate = analysis::estimateFundamental(spectrum.data(), sampleRate);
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
        const auto estimate = analysis::estimateFundamental(spectrum.data(), sampleRate);
        const auto note = analysis::describeNote(estimate.frequency, 4);
        check(estimate.valid && note.name == "La 3" && std::abs(note.cents - 20) <= 2,
              "La 3 20 cents alto: " + note.name + " " + juce::String(note.cents) + " cents");

        // negatives
        {
            auto silent = makeProcessor(sampleRate);
            feed(*silent, sampleRate, 2.0, [](juce::int64, int) { return 0.0f; });
            const auto s = liveSpectrum(*silent);
            check(!analysis::estimateFundamental(s.data(), sampleRate).valid, "silencio: sin nota");
        }
        for (int seed = 1; seed <= 3; ++seed)
        {
            std::mt19937 rng(static_cast<unsigned>(seed));
            std::normal_distribution<float> gauss(0.0f, 0.1f);
            auto noisy = makeProcessor(sampleRate);
            feed(*noisy, sampleRate, 3.0, [&](juce::int64, int) { return gauss(rng); });
            const auto s = liveSpectrum(*noisy);
            check(!analysis::estimateFundamental(s.data(), sampleRate).valid, "ruido blanco: sin nota (semilla " + juce::String(seed) + ")");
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

    std::vector<float> average(Processor::spectrumBins), maximum(Processor::spectrumBins);
    for (int bin = 0; bin < Processor::spectrumBins; ++bin)
    {
        average[static_cast<size_t>(bin)] = processor->getHistoryAverageMagnitude(bin);
        maximum[static_cast<size_t>(bin)] = processor->getHistoryMaximumMagnitude(bin);
    }
    const auto averagePeak = analysis::findBandPeak(average.data(), sampleRate, 250.0, 2000.0);
    const auto maximumPeak = analysis::findBandPeak(maximum.data(), sampleRate, 250.0, 2000.0);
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
            foundAccentedGroup = foundAccentedGroup || group->getText() == juce::String::fromUTF8("Análisis en vivo");
        }
        if (auto* button = dynamic_cast<juce::TextButton*>(component))
            check(!hasMojibake(button->getButtonText()), "botón sin mojibake: "_u + button->getButtonText());
        if (auto* label = dynamic_cast<juce::Label*>(component))
            check(!hasMojibake(label->getText()), "etiqueta sin mojibake: " + label->getText());
        if (auto* combo = dynamic_cast<juce::ComboBox*>(component))
            for (int i = 0; i < combo->getNumItems(); ++i)
                check(!hasMojibake(combo->getItemText(i)), "opción sin mojibake: "_u + combo->getItemText(i));
    }
    check(foundAccentedGroup, "el grupo \"Análisis en vivo\" conserva la tilde"_u);

    ResultTextEditor* result = nullptr;
    ShortcutAwareTextEditor* frequency = nullptr;
    for (auto* component : all)
    {
        if (auto* r = dynamic_cast<ResultTextEditor*>(component)) result = r;
        else if (auto* f = dynamic_cast<ShortcutAwareTextEditor*>(component)) frequency = f;
    }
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
        { 'T', 0, "Ctrl+Alt+T", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::leftKey, 0, "Ctrl+Alt+Izquierda", "Todavía no hay posiciones musicales"_u },
        { juce::KeyPress::rightKey, 0, "Ctrl+Alt+Derecha", "Todavía no hay posiciones musicales"_u },
        { 'P', juce::ModifierKeys::shiftModifier, "Ctrl+Alt+Mayús+P"_u, "historial está vacío"_u },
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
            const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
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
        feedSamples(*processor, std::max<juce::int64>(static_cast<juce::int64>(sampleRate * 3.0), 32768 + 8192 * 14),
                    sine(1000.0, 0.5, sampleRate), 1024, 2, nullptr, sampleRate);
        const auto spectrum = liveSpectrum(*processor);
        const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
        const auto binWidth = analysis::binWidthFor(sampleRate);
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
        const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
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
        std::vector<float> average(Processor::spectrumBins), maximum(Processor::spectrumBins);
        for (int bin = 0; bin < Processor::spectrumBins; ++bin)
        {
            average[static_cast<size_t>(bin)] = processor->getHistoryAverageMagnitude(bin);
            maximum[static_cast<size_t>(bin)] = processor->getHistoryMaximumMagnitude(bin);
        }
        check(allFinite(average) && allFinite(maximum), "el historial sigue siendo finito");
        const auto peak = analysis::findBandPeak(spectrum.data(), sampleRate, 500.0, 2000.0);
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
    ResultTextEditor* result = nullptr;
    for (auto* component : all)
        if (auto* r = dynamic_cast<ResultTextEditor*>(component)) result = r;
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
            ResultTextEditor* result = nullptr;
            juce::Label* status = nullptr;
            for (auto* component : all)
            {
                if (auto* r = dynamic_cast<ResultTextEditor*>(component)) result = r;
                if (auto* l = dynamic_cast<juce::Label*>(component); l != nullptr && l->getTitle() == "Estado de NVDA"_u) status = l;
            }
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
    std::vector<float> scratch(Processor::spectrumBins);
    while (!audioDone.load())
    {
        switch (iterations % 12)
        {
            case 0:  if (iterations % 120 == 0) processor->startHistoryCapture(); break;
            case 1:  for (int b = 0; b < Processor::spectrumBins; ++b) scratch[static_cast<size_t>(b)] = processor->getMagnitude(b); break;
            case 2:  for (int b = 0; b < Processor::spectrumBins; b += 7) scratch[static_cast<size_t>(b)] = processor->getHistoryAverageMagnitude(b) + processor->getHistoryMaximumMagnitude(b); break;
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
}

int main()
{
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
    testRobustness();
    testStaleAudioNotice();
    testSpeechService();
    testConcurrency();
    testTiming();

    std::cout << "\n" << checks << " comprobaciones, " << failures << " fallos" << std::endl;
    return failures == 0 ? 0 : 1;
}
