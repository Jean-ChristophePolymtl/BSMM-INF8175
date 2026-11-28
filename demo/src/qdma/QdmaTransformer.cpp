#include <Eigen/Dense>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

namespace {

constexpr int kUsers = 4;
constexpr int kAntennas = 16;
constexpr int kValuesPerUser = 32;
constexpr int kValueCount = 128;

constexpr const char *kQdmaScript = "../qdma/scripts/run_transformer_qdma.sh";
constexpr const char *kInputFile = "input.bin";
constexpr const char *kOutputFile = "output.bin";

bool writeQdmaInput(const Eigen::MatrixXcf &channelMatrix) {

  if (channelMatrix.rows() != kUsers || channelMatrix.cols() != kAntennas) {
    std::cerr << "Invalid channel matrix dimensions\n";
    return false;
  }

  std::ofstream file(kInputFile, std::ios::binary);

  if (!file) {
    std::cerr << "Unable to create QDMA input file\n";
    return false;
  }

  for (int user = 0; user < kUsers; ++user) {
    for (int antenna = 0; antenna < kAntennas; ++antenna) {
      
        const std::complex<float> value = channelMatrix(user, antenna);

      const float components[2] = {value.real(), value.imag()};

      for (float component : components) {
        long long q22 = std::llround(static_cast<double>(component) *(1LL << 22));

        q22 = std::max(q22, -8388608LL);
        q22 = std::min(q22,  8388607LL);

        const int32_t storedValue = static_cast<int32_t>(q22);

        file.write(reinterpret_cast<const char *>(&storedValue), sizeof(storedValue));
      }
    }
  }

  return file.good();
}


bool readQdmaOutput(Eigen::MatrixXcf &precodingMatrix) {
  std::ifstream file(kOutputFile, std::ios::binary);

  if (!file) {
    std::cerr << "Unable to open QDMA output file\n";
    return false;
  }

  std::array<float, kValueCount> output{};

  file.read(reinterpret_cast<char *>(output.data()), output.size() * sizeof(float));

  if (file.gcount() != static_cast<std::streamsize>(output.size() * sizeof(float))) {
    std::cerr << "Invalid QDMA output size\n";
    return false;
  }

  precodingMatrix.resize(kAntennas, kUsers);

  for (int user = 0; user < kUsers; ++user) {
    for (int antenna = 0; antenna < kAntennas; ++antenna) {
      const int index = user * kValuesPerUser + antenna * 2;
      precodingMatrix(antenna, user) = std::complex<float>(output[index], output[index + 1]);
    }
  }

  return true;
}

} // namespace


namespace INF8503::qdma {

bool calculateTransformer(const Eigen::MatrixXcf &channelMatrix, Eigen::MatrixXcf &precodingMatrix) {

  if (!writeQdmaInput(channelMatrix)) {
    return false;
  }

  const std::string command = std::string(kQdmaScript) + " " + kInputFile + " " + kOutputFile;

  const int status = std::system(command.c_str());

  if (status != 0) {
    std::cerr << "QDMA inference failed\n";
    return false;
  }

  return readQdmaOutput(precodingMatrix);
}

} // namespace INF8503::qdma