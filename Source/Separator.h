#pragma once
#include <JuceHeader.h>
#include <onnxruntime_cxx_api.h>
#define NOMINMAX
#define NOGDI
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// Orden de salida de htdemucs_6s
enum { Drums, Bass, Other, Vocals, Guitar, Piano, NumStems };
using Buffer = juce::AudioBuffer<float>;

inline Buffer resample(const Buffer& in, double from, double to)
{
    if (std::abs(from - to) < 0.5) return in;
    const double ratio = from / to;
    const int n = (int) std::ceil(in.getNumSamples() / ratio);
    Buffer out(2, n);
    for (int c = 0; c < 2; ++c) {
        juce::WindowedSincInterpolator r;
        const int lat = (int) std::round(r.getBaseLatency() / ratio);
        std::vector<float> tmp((size_t) (n + lat));
        r.process(ratio, in.getReadPointer(c), tmp.data(), n + lat, in.getNumSamples(), 0);
        out.copyFrom(c, 0, tmp.data() + lat, n);
    }
    return out;
}

inline void loadRuntime()
{
    static bool ready = false;
    if (ready) return;
    auto dll = juce::File::getSpecialLocation(juce::File::currentExecutableFile)
                   .getSiblingFile("onnxruntime.dll");
    if (! LoadLibraryW(dll.getFullPathName().toWideCharPointer()))
        throw std::runtime_error("Falta onnxruntime.dll junto al plugin");
    Ort::InitApi();
    ready = true;
}

// Inferencia real por bloques con solapamiento. Devuelve false si se cancela.
inline bool separate(const Buffer& source, double sr, const juce::File& model,
                     float overlap, bool enhanced, std::array<Buffer, NumStems>& stems,
                     std::atomic<float>& progress, std::atomic<bool>& cancel)
{
    constexpr int L = 343980;
    loadRuntime();
    Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "vstproduce");
    Ort::SessionOptions opt;
    opt.SetIntraOpNumThreads(juce::jmax(1, juce::SystemStats::getNumCpus() / 2));
    Ort::Session session(env, model.getFullPathName().toWideCharPointer(), opt);
    Ort::AllocatorWithDefaultOptions alloc;
    auto inName = session.GetInputNameAllocated(0, alloc);
    auto outName = session.GetOutputNameAllocated(0, alloc);
    const char* ins[] { inName.get() };
    const char* outs[] { outName.get() };

    Buffer mix = resample(source, sr, 44100.0);
    const int n = mix.getNumSamples();
    double mean = 0, var = 0;
    for (int i = 0; i < n; ++i) mean += 0.5 * (mix.getSample(0, i) + mix.getSample(1, i));
    mean /= n;
    for (int i = 0; i < n; ++i)
        var += juce::square(0.5 * (mix.getSample(0, i) + mix.getSample(1, i)) - mean);
    const float m = (float) mean, sd = (float) std::sqrt(var / n) + 1.0e-8f;

    for (auto& s : stems) { s.setSize(2, n); s.clear(); }
    std::vector<float> weight((size_t) n, 0.0f), input((size_t) 2 * L);
    const int hop = (int) (L * (1.0f - overlap));
    const int blocks = n <= L ? 1 : 1 + (n - L + hop - 1) / hop;
    const int passes = enhanced ? 2 : 1;   // 2a pasada con polaridad invertida
    const std::array<int64_t, 3> shape { 1, 2, L };
    auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    for (int b = 0; b < blocks; ++b) {
        const int start = b * hop, len = juce::jmin(L, n - start);
        for (int p = 0; p < passes; ++p) {
            if (cancel) return false;
            const float sign = p == 0 ? 1.0f : -1.0f;
            std::fill(input.begin(), input.end(), 0.0f);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < len; ++i)
                    input[(size_t) (c * L + i)] = sign * (mix.getSample(c, start + i) - m) / sd;
            auto tensor = Ort::Value::CreateTensor<float>(mem, input.data(), input.size(),
                                                          shape.data(), shape.size());
            auto result = session.Run(Ort::RunOptions{nullptr}, ins, &tensor, 1, outs, 1);
            if (result[0].GetTensorTypeAndShapeInfo().GetElementCount() != (size_t) NumStems * 2 * L)
                throw std::runtime_error("El modelo no es htdemucs_6s compatible");
            const float* out = result[0].GetTensorData<float>();
            for (int i = 0; i < len; ++i) {
                const float w = (float) juce::jmin(i + 1, L - i) / (L / 2);
                if (p == 0) weight[(size_t) (start + i)] += w;
                for (int s = 0; s < NumStems; ++s)
                    for (int c = 0; c < 2; ++c)
                        stems[(size_t) s].addSample(c, start + i,
                            w * (sign * out[(s * 2 + c) * L + i] * sd + m / NumStems) / passes);
            }
            progress = (float) (b * passes + p + 1) / (blocks * passes);
        }
    }
    for (auto& s : stems) {
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < n; ++i)
                s.setSample(c, i, s.getSample(c, i) / weight[(size_t) i]);
        s = resample(s, 44100.0, sr);
    }
    return true;
}
