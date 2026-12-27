// Sound output: 8 kHz mono through the Windows wave mapper.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AudioOut {
public:
    ~AudioOut() { stop(); }
    static std::vector<std::string> devices();        // [0] is the Windows default
    bool start(int device);                           // index into devices()
    void stop();
    void play(const float* pcm8k, int n);
    float level() const { return level_; }
private:
    std::thread t_;
    std::atomic<bool> quit_{false};
    std::atomic<float> level_{0};
    std::mutex m_;
    std::vector<float> q_;
    void run(void* handle);
};
