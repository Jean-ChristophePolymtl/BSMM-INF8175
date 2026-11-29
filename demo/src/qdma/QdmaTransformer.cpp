#include <Eigen/Dense>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <thread>

#include <sys/types.h>


namespace INF8503::qdma {

int openDevice(const char *devicePath);
bool writeDevice(int fileDescriptor, off_t address, const void *data, std::size_t size);
bool readDevice(int fileDescriptor, off_t address, void *data, std::size_t size);

} // namespace INF8503::qdma


namespace {

constexpr int kUsers = 4;
constexpr int kAntennas = 16;
constexpr int kComponentsPerComplexValue = 2;
constexpr int kValuesPerUser = kAntennas * kComponentsPerComplexValue;
constexpr int kValueCount = kUsers * kValuesPerUser;

constexpr std::size_t kInputSize = kValueCount * sizeof(int32_t);
constexpr std::size_t kOutputSize = kValueCount * sizeof(float);

/*
 * Périphérique QDMA
 */
constexpr const char *kQdmaDevice = "/dev/qdma01000-MM-0";

/*
 * Adresses AXI de la BRAM partagée
 */
constexpr off_t kInputAddress = static_cast<off_t>(0xC0000000ULL);
constexpr off_t kOutputAddress = static_cast<off_t>(0xC0000800ULL);
constexpr off_t kCommandAddress = static_cast<off_t>(0xC0001000ULL);
constexpr off_t kStatusAddress = static_cast<off_t>(0xC0001004ULL);

/*
 * Commandes envoyées au MicroBlaze
 */
constexpr uint32_t kCommandNone = 0U;
constexpr uint32_t kCommandStart = 1U;


/*
 * Statuts écrits par le MicroBlaze
 */
constexpr uint32_t kStatusIdle = 0U;
constexpr uint32_t kStatusBusy = 1U;
constexpr uint32_t kStatusDone = 2U;
constexpr uint32_t kStatusError = 3U;


/*
 * TODO: remplacé par la normalisation exacte utilisée pendant l'entraînement du Transformer
 */
constexpr double kTestInputGain = 512.0;


/*
 * Paramètres du polling
 */
constexpr auto kPollingInterval = std::chrono::microseconds(50);
constexpr auto kInferenceTimeout = std::chrono::seconds(1);


/*
 * Ouvre le périphérique lors de la première inférence
 * Les inférences suivantes réutilisent le même descripteur
 */
int getQdmaFileDescriptor()
{
    static int fileDescriptor = -1;

    if (fileDescriptor < 0) {
        fileDescriptor = INF8503::qdma::openDevice(kQdmaDevice);
    }

    return fileDescriptor;
}


/*
 * Convertit la matrice complexe H en 128 entiers Q22
 *
 * channelMatrix est organisée comme (user, antenna)
 *
 * L'ordre attendu par le Transformer est :
 *     Im(H[0][0]), Re(H[0][0]),
 *     Im(H[1][0]), Re(H[1][0]),
 */
bool createQdmaInput(const Eigen::MatrixXcf &channelMatrix, std::array<int32_t, kValueCount> &input)
{
    if (channelMatrix.rows() != kUsers || channelMatrix.cols() != kAntennas) {
        std::cerr
            << "Invalid channel matrix dimensions: "
            << channelMatrix.rows()
            << " x "
            << channelMatrix.cols()
            << '\n';

        return false;
    }

    std::size_t inputIndex = 0;

    for (int user = 0; user < kUsers; ++user) {
        for (int antenna = 0; antenna < kAntennas; ++antenna) {

            const std::complex<float> value = channelMatrix(user, antenna);
            
            const float components[2] = {value.imag(),value.real()};

            for (const float component : components) {
                long long quantizedValue = std::llround(static_cast<double>(component) * kTestInputGain * static_cast<double>(1LL << 22));

                quantizedValue = std::max(quantizedValue, -8388608LL);
                quantizedValue = std::min(quantizedValue, 8388607LL);

                input[inputIndex] = static_cast<int32_t>(quantizedValue);

                ++inputIndex;
            }
        }
    }

    return inputIndex == input.size();
}


/*
 * Reconstruit la matrice complexe 16 x 4 à partir des 128 valeurs float produites par le Transformer
 */
void decodeQdmaOutput(const std::array<float, kValueCount> &output, Eigen::MatrixXcf &precodingMatrix)
{
    precodingMatrix.resize(kAntennas, kUsers);

    for (int user = 0; user < kUsers; ++user) {
        for (int antenna = 0; antenna < kAntennas; ++antenna) {
            const std::size_t outputIndex = static_cast<std::size_t>(user * kValuesPerUser + antenna * 2);
            precodingMatrix(antenna, user) = std::complex<float>(output[outputIndex], output[outputIndex + 1]);
        }
    }
}


/*
 * Lance une inférence complète
 */
bool runQdmaInference(int fileDescriptor, const std::array<int32_t, kValueCount> &input, std::array<float, kValueCount> &output)
{
    /*
     * 1. Écrire la matrice d'entrée dans la BRAM.
     */
    if (!INF8503::qdma::writeDevice(fileDescriptor, kInputAddress, input.data(), kInputSize)) {
        std::cerr << "Unable to write the Transformer input\n";
        return false;
    }

    /*
     * 2. Remettre le statut partagé à IDLE
     */
    const uint32_t idleStatus = kStatusIdle;

    if (!INF8503::qdma::writeDevice(fileDescriptor, kStatusAddress, &idleStatus, sizeof(idleStatus))) {
        std::cerr << "Unable to reset the Transformer status\n";
        return false;
    }

    /*
     * 3. Envoyer la commande START
     */
    const uint32_t startCommand = kCommandStart;

    if (!INF8503::qdma::writeDevice(fileDescriptor, kCommandAddress, &startCommand, sizeof(startCommand))) {
        std::cerr << "Unable to send the START command\n";
        return false;
    }

    /*
     * 4. Attendre STATUS_DONE
     */
    const auto deadline = std::chrono::steady_clock::now() + kInferenceTimeout;

    uint32_t status = kStatusIdle;

    while (true) {
        if (!INF8503::qdma::readDevice(fileDescriptor, kStatusAddress, &status, sizeof(status))) {
            std::cerr << "Unable to read the Transformer status\n";
            return false;
        }

        if (status == kStatusDone) {
            break;
        }

        if (status == kStatusError) {
            std::cerr << "The MicroBlaze reported an error\n";
            return false;
        }

        if (status != kStatusIdle && status != kStatusBusy) {
            std::cerr << "Invalid Transformer status: " << status << '\n';
            return false;
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            std::cerr << "Transformer inference timed out\n";
            return false;
        }

        std::this_thread::sleep_for(kPollingInterval);
    }

    /*
     * 5. Lire les 128 valeurs de sortie
     */
    if (!INF8503::qdma::readDevice(fileDescriptor, kOutputAddress, output.data(), kOutputSize)) {
        std::cerr << "Unable to read the Transformer output\n";
        return false;
    }

    /*
     * 6. Remettre le statut à IDLE pour le prochain appel
     */
    if (!INF8503::qdma::writeDevice(fileDescriptor, kStatusAddress, &idleStatus, sizeof(idleStatus))) {
        std::cerr << "Unable to acknowledge Transformer completion\n";
        return false;
    }

    return true;
}

} // namespace


namespace INF8503::qdma {

/*
 * Interface utilisée par Application.cpp
 */
bool calculateTransformer(const Eigen::MatrixXcf &channelMatrix, Eigen::MatrixXcf &precodingMatrix)
{
    const int fileDescriptor = getQdmaFileDescriptor();

    if (fileDescriptor < 0) {
        return false;
    }

    std::array<int32_t, kValueCount> input{};
    std::array<float, kValueCount> output{};

    if (!createQdmaInput(channelMatrix, input)) {
        return false;
    }

    if (!runQdmaInference(fileDescriptor, input, output)) {
        return false;
    }

    decodeQdmaOutput(output, precodingMatrix);

    return true;
}

} // namespace INF8503::qdma