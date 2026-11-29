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

constexpr std::size_t kInputSize = kValueCount * sizeof(std::int32_t);
constexpr std::size_t kOutputSize = kValueCount * sizeof(float);

/*
 * L'entree du Transformer est encodee en Q22
 */
constexpr double kQ22Scale = static_cast<double>(1ULL << 22);

/*
 * Limites du format signe sur 24 bits utilise pour transporter les valeurs Q22
 */
constexpr long long kQ22Minimum = -(1LL << 23);
constexpr long long kQ22Maximum = (1LL << 23) - 1;

/*
 * Peripherique QDMA
 */
constexpr const char *kQdmaDevice = "/dev/qdma01000-MM-0";

/*
 * Adresses AXI de la BRAM partagee
 */
constexpr off_t kInputAddress = static_cast<off_t>(0xC0000000ULL);
constexpr off_t kOutputAddress = static_cast<off_t>(0xC0000800ULL);
constexpr off_t kCommandAddress = static_cast<off_t>(0xC0001000ULL);
constexpr off_t kStatusAddress = static_cast<off_t>(0xC0001004ULL);

/*
 * Commandes envoyees au MicroBlaze
 */
constexpr std::uint32_t kCommandStart = 1U;

/*
 * Statuts ecrits par le MicroBlaze
 */
constexpr std::uint32_t kStatusIdle = 0U;
constexpr std::uint32_t kStatusBusy = 1U;
constexpr std::uint32_t kStatusDone = 2U;
constexpr std::uint32_t kStatusError = 3U;

/*
 * Parametres du polling
 */
constexpr auto kPollingInterval = std::chrono::microseconds(50);
constexpr auto kInferenceTimeout = std::chrono::seconds(1);


/*
 * Ouvre le peripherique lors de la premiere inference
 * Les appels suivants reutilisent le meme descripteur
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
 * Convertit un nombre flottant normalise en entier Q22
 */
std::int32_t convertToQ22(double value)
{
    long long quantizedValue = std::llround(value * kQ22Scale);

    quantizedValue = std::clamp(quantizedValue, kQ22Minimum, kQ22Maximum);

    return static_cast<std::int32_t>(quantizedValue);
}


/*
 * Convertit la matrice complexe H en 128 entiers Q22
 *
 * channelMatrix est organisee comme (user, antenna), donc 4 x 16.
 *
 * Le preprocessing reproduit le code Python d'entrainement :
 *
 *   r_sig      = conjugate(channel)
 *   r_sig_norm = r_sig / sqrt(sum(abs(r_sig) ** 2))
 *
 * Apres transpose(1, 2, 0).reshape(S, -1), l'ordre est :
 *
 *   Im(conj(H[0][0])), Re(conj(H[0][0])),
 *   Im(conj(H[0][1])), Re(conj(H[0][1])),
 *   ...
 */
bool createQdmaInput(const Eigen::MatrixXcf &channelMatrix, std::array<std::int32_t, kValueCount> &input)
{
    if (channelMatrix.rows() != kUsers || channelMatrix.cols() != kAntennas) {
        std::cerr
            << "Invalid channel matrix dimensions: "
            << channelMatrix.rows()
            << " x "
            << channelMatrix.cols()
            << " (expected 4 x 16)\n";

        return false;
    }

    /*
     * Eigen::MatrixXcf::norm() calcule la norme de Frobenius : sqrt(sum(abs(H) ** 2))
     * La conjugaison ne change pas cette norme
     */
    const double channelNorm = static_cast<double>(channelMatrix.norm());

    if (!std::isfinite(channelNorm) || channelNorm <= 1.0e-12) {
        std::cerr << "Cannot normalize an invalid or zero channel matrix\n";
        return false;
    }

    std::size_t inputIndex = 0;

    for (int user = 0; user < kUsers; ++user) {
        for (int antenna = 0; antenna < kAntennas; ++antenna) {
            const std::complex<double> normalizedValue = std::conj(static_cast<std::complex<double>>(channelMatrix(user, antenna))) / channelNorm;

            /*
             * Le modele attend Im puis Re pour chaque antenne
             */
            input[inputIndex++] = convertToQ22(normalizedValue.imag());
            input[inputIndex++] = convertToQ22(normalizedValue.real());
        }
    }

    return inputIndex == input.size();
}


/*
 * Reconstruit la matrice complexe 16 x 4 a partir des 128 valeurs float
 *
 * Pour chaque utilisateur, transformer_top produit :
 *
 *   Re(W[0]), ..., Re(W[15]),
 *   Im(W[0]), ..., Im(W[15]).
 *
 * Les sorties ne sont donc pas entrelacees
 */
bool decodeQdmaOutput(const std::array<float, kValueCount> &output, Eigen::MatrixXcf &precodingMatrix)
{
    precodingMatrix.resize(kAntennas, kUsers);

    for (int user = 0; user < kUsers; ++user) {
        const std::size_t userOffset = static_cast<std::size_t>(user * kValuesPerUser);

        for (int antenna = 0; antenna < kAntennas; ++antenna) {

            const std::size_t realIndex = userOffset + static_cast<std::size_t>(antenna);
            const std::size_t imaginaryIndex = userOffset + kAntennas + static_cast<std::size_t>(antenna);

            const float realPart = output[realIndex];
            const float imaginaryPart = output[imaginaryIndex];

            if (!std::isfinite(realPart) || !std::isfinite(imaginaryPart)) {
                std::cerr << "Transformer output contains NaN or infinity\n";
                return false;
            }

            precodingMatrix(antenna, user) = std::complex<float>(realPart, imaginaryPart);
        }
    }

    /*
     * Reproduit la normalisation appliquee avant le calcul du sum-rate :
     * out_n = out_hls / (norm(out_hls) + 1e-8)
     */
    const float outputNorm = precodingMatrix.norm();

    if (!std::isfinite(outputNorm) || outputNorm <= 1.0e-8F) {
        std::cerr << "Transformer produced a zero or invalid precoding matrix\n";
        return false;
    }

    precodingMatrix /= outputNorm;

    return true;
}


/*
 * Lance une inference complete
 */
bool runQdmaInference(int fileDescriptor, const std::array<std::int32_t, kValueCount> &input, std::array<float, kValueCount> &output)
{
    /*
     * Les petits tampons de commande sont alignes comme les tampons DMA
     */
    alignas(4096) std::uint32_t idleStatus = kStatusIdle;
    alignas(4096) std::uint32_t startCommand = kCommandStart;
    alignas(4096) std::uint32_t status = kStatusIdle;

    /*
     * 1. Ecrire la matrice d'entree dans la BRAM
     */
    if (!INF8503::qdma::writeDevice(fileDescriptor, kInputAddress, input.data(), kInputSize)) {
        std::cerr << "Unable to write the Transformer input\n";
        return false;
    }

    /*
     * 2. Remettre le statut partage a IDLE
     */
    if (!INF8503::qdma::writeDevice( fileDescriptor, kStatusAddress, &idleStatus, sizeof(idleStatus))) {
        std::cerr << "Unable to reset the Transformer status\n";
        return false;
    }

    /*
     * 3. Envoyer la commande START
     */
    if (!INF8503::qdma::writeDevice( fileDescriptor, kCommandAddress, &startCommand, sizeof(startCommand))) {
        std::cerr << "Unable to send the START command\n";
        return false;
    }

    /*
     * 4. Attendre STATUS_DONE
     */
    const auto deadline = std::chrono::steady_clock::now() + kInferenceTimeout;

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
     * 6. Acquitter la completion pour le prochain appel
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
 * Interface utilisee par Application.cpp
 */
bool calculateTransformer(const Eigen::MatrixXcf &channelMatrix, Eigen::MatrixXcf &precodingMatrix)
{
    const int fileDescriptor = getQdmaFileDescriptor();

    if (fileDescriptor < 0) {
        return false;
    }

    /*
     * Les tampons sont alignes sur une page pour les transferts QDMA
     */
    alignas(4096) std::array<std::int32_t, kValueCount> input{};
    alignas(4096) std::array<float, kValueCount> output{};

    if (!createQdmaInput(channelMatrix, input)) {
        return false;
    }

    if (!runQdmaInference(fileDescriptor, input, output)) {
        return false;
    }

    if (!decodeQdmaOutput(output, precodingMatrix)) {
        return false;
    }

    return true;
}

} // namespace INF8503::qdma
