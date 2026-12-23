// Runs the audio analysis over raw 16 kHz mono s16le files, as if they played live.
//   rhythm_test [-v] FILE...     prints what she would think each sound is
#include "../src/audio.cpp"

#include <cstdio>

int main(int argc, char** argv) {
    bool verbose = false;
    for (int i = 1; i < argc; ++i) {
        const std::string path = argv[i];
        if (path == "-v") {
            verbose = true;
            continue;
        }
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return 1;
        cm::Analyzer analyzer;
        std::int16_t samples[cm::kFrameSamples];
        double now = 100.0;
        double musicAt = -1.0;
        double musicTime = 0.0;
        std::vector<double> beats;
        std::uint64_t seen = 0;
        float score[4] = {};
        int steps = 0;
        while (std::fread(samples, 2, cm::kFrameSamples, file) == cm::kFrameSamples) {
            now += 0.02;
            analyzer.frame(samples, cm::kFrameSamples, now);
            const cm::Rhythm& r = analyzer.rhythm;
            if (r.music()) {
                musicTime += 0.02;
                if (musicAt < 0.0) musicAt = now - 100.0;
            }
            if (r.beats() != seen) {
                seen = r.beats();
                beats.push_back(r.lastBeat() - 100.0);
            }
            if (++steps % 50 == 0 && now > 104.0) {
                score[0] += r.gaps();
                score[1] += r.sustain();
                score[2] += r.periodicity();
                score[3] += r.score();
                if (verbose) {
                    std::printf("  %4.0fs gaps %.2f sustain %.3f periodic %.2f hiss %.2f level %.2f bass %.2f score %.2f bpm %.0f %s\n",
                                now - 100.0, r.gaps(), r.sustain(), r.periodicity(), r.hiss(),
                                analyzer.level, analyzer.bass, r.score(),
                                r.bpm(), r.music() ? "MUSIC" : "");
                }
            }
        }
        std::fclose(file);
        const float n = static_cast<float>(std::max(1, steps / 50 - 4));
        std::printf("%-16s music %3.0f%% from %4.1fs | gaps %.2f sustain %.3f periodic %.2f hiss %.2f score %.2f | "
                    "bpm %5.1f beats",
                    path.substr(path.find_last_of('/') + 1).c_str(),
                    100.0 * musicTime / (steps * 0.02), musicAt, score[0] / n, score[1] / n,
                    score[2] / n, analyzer.rhythm.hiss(), score[3] / n, analyzer.rhythm.bpm());
        for (std::size_t k = beats.size() > 4 ? beats.size() - 4 : 0; k < beats.size(); ++k) {
            std::printf(" %.2f", beats[k]);
        }
        std::printf("\n");
    }
    return 0;
}
