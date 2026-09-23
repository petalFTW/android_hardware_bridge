/* SPDX-License-Identifier: Apache-2.0 */
#include "Analyzer.h"
#include <array>
#include <cstdlib>
#include <fstream>
#include <iostream>
int main(int argc, char** argv) {
    if (argc != 3) return 2;
    bridge::Analyzer a(std::atoi(argv[1]), 1);
    std::ifstream file(argv[2], std::ios::binary);
    if (!file) return 2;
    std::array<float, 512> buf;
    while (file.read(reinterpret_cast<char*>(buf.data()), sizeof(buf)) || file.gcount())
        a.process(buf.data(), file.gcount() / sizeof(float));
    const auto& r = a.analysis();
    std::cout << "{\"bpm\":" << r.bpm << ",\"confidence\":" << r.tempoConfidence << "}\n";
}
