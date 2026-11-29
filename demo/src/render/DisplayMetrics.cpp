#include "render/DisplayMetrics.h"

#include "constants.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace INF8503::render {

namespace {

float findPeakAngle(
    const std::vector<float> &powerDb)
{
    if (powerDb.empty()) {
        return 0.0F;
    }

    const auto maximum =
        std::max_element(
            powerDb.begin(),
            powerDb.end()
        );

    const std::size_t index =
        static_cast<std::size_t>(
            std::distance(
                powerDb.begin(),
                maximum
            )
        );

    return
        360.0F *
        static_cast<float>(index) /
        static_cast<float>(powerDb.size());
}


float calculateAngularError(
    float referenceAngle,
    float bismoAngle)
{
    float difference =
        std::abs(referenceAngle - bismoAngle);

    if (difference > 180.0F) {
        difference = 360.0F - difference;
    }

    return difference;
}


float calculatePatternRmse(
    const std::vector<float> &reference,
    const std::vector<float> &bismo)
{
    if (
        reference.empty() ||
        reference.size() != bismo.size()
    ) {
        return 0.0F;
    }

    double squaredError = 0.0;
    std::size_t validValues = 0;

    for (
        std::size_t index = 0;
        index < reference.size();
        ++index
    ) {
        if (
            !std::isfinite(reference[index]) ||
            !std::isfinite(bismo[index])
        ) {
            continue;
        }

        const float referenceValue =
            std::clamp(
                reference[index],
                constants::MIN_DB,
                constants::MAX_DB
            );

        const float bismoValue =
            std::clamp(
                bismo[index],
                constants::MIN_DB,
                constants::MAX_DB
            );

        const double error =
            static_cast<double>(
                bismoValue - referenceValue
            );

        squaredError += error * error;
        ++validValues;
    }

    if (validValues == 0) {
        return 0.0F;
    }

    return static_cast<float>(
        std::sqrt(
            squaredError /
            static_cast<double>(validValues)
        )
    );
}


void drawLabel(
    const char *label,
    const char *value,
    float panelX,
    float panelWidth,
    float y)
{
    constexpr int fontSize = 18;
    constexpr float margin = 15.0F;

    DrawText(
        label,
        static_cast<int>(panelX + margin),
        static_cast<int>(y),
        fontSize,
        DARKGRAY
    );

    const int valueWidth =
        MeasureText(value, fontSize);

    DrawText(
        value,
        static_cast<int>(
            panelX +
            panelWidth -
            margin -
            valueWidth
        ),
        static_cast<int>(y),
        fontSize,
        BLACK
    );
}

} // namespace


void updateHardwareLatency(
    DisplayMetrics &metrics,
    std::uint64_t cycles,
    double clockFrequencyHz)
{
    if (clockFrequencyHz <= 0.0) {
        metrics.hardwareLatencyUs = 0.0;
        return;
    }

    metrics.hardwareLatencyUs =
        static_cast<double>(cycles) *
        1000000.0 /
        clockFrequencyHz;
}

float calculateUserAngle(
    const model::User &user)
{
    constexpr float pi = 3.14159265358979323846F;

    const float deltaX = user.getX() - constants::CENTER.x;
    const float deltaY = user.getY() - constants::CENTER.y;

    float angle = std::atan2(deltaY, deltaX) * 180.0F / pi;

    if (angle < 0.0F) {
        angle += 360.0F;
    }

    return angle;
}


float getPowerAtAngle(const std::vector<float> &powerDb, float angleDeg)
{
    if (powerDb.empty()) {
        return 0.0F;
    }

    const float normalizedAngle =
        std::fmod(angleDeg + 360.0F, 360.0F);

    const std::size_t index =
        static_cast<std::size_t>(
            std::round(normalizedAngle * static_cast<float>(powerDb.size()) / 360.0F)
        ) % powerDb.size();

    const float power = powerDb[index];

    if (!std::isfinite(power)) {
        return constants::MIN_DB;
    }

    return power;
}


void updateQualityMetrics(
    DisplayMetrics &metrics,
    const std::vector<float> &referencePowerDb,
    const std::vector<float> &bismoPowerDb,
    const model::User &user)
{
    metrics.userAngleDeg =
        calculateUserAngle(user);

    metrics.referencePowerAtUserDb =
        getPowerAtAngle(
            referencePowerDb,
            metrics.userAngleDeg
        );

    metrics.bismoPowerAtUserDb =
        getPowerAtAngle(
            bismoPowerDb,
            metrics.userAngleDeg
        );

    metrics.powerDifferenceAtUserDb =
        metrics.bismoPowerAtUserDb -
        metrics.referencePowerAtUserDb;

    metrics.patternRmseDb =
        calculatePatternRmse(
            referencePowerDb,
            bismoPowerDb
        );
}


void drawMetricsPanel(const DisplayMetrics &metrics)
{
    constexpr float panelWidth = 285.0F;
    constexpr float panelHeight = 325.0F;
    constexpr float panelMargin = 15.0F;

    const float panelX = static_cast<float>(GetScreenWidth()) - panelWidth - panelMargin;
    constexpr float panelY = 15.0F;

    const Rectangle panel{
        panelX,
        panelY,
        panelWidth,
        panelHeight
    };

    DrawRectangleRounded(
        panel,
        0.05F,
        8,
        Fade(LIGHTGRAY, 0.92F)
    );

    DrawRectangleLinesEx(
        panel,
        1.0F,
        GRAY
    );

    /*
     * Performance du Transformer FPGA
     */
    DrawText(
        "TRANSFORMER FPGA",
        static_cast<int>(panelX + 15.0F),
        static_cast<int>(panelY + 15.0F),
        20,
        DARKBLUE
    );

    char value[64];

    std::snprintf(
        value,
        sizeof(value),
        "%.2f us",
        metrics.hardwareLatencyUs
    );

    drawLabel(
        "Latence materielle",
        value,
        panelX,
        panelWidth,
        panelY + 55.0F
    );

    std::snprintf(
        value,
        sizeof(value),
        "%.2f ms",
        metrics.totalLatencyMs
    );

    drawLabel(
        "Latence totale",
        value,
        panelX,
        panelWidth,
        panelY + 82.0F
    );

    /*
     * Séparation
     */
    DrawLine(
        static_cast<int>(panelX + 15.0F),
        static_cast<int>(panelY + 119.0F),

        static_cast<int>(
            panelX +
            panelWidth -
            15.0F
        ),

        static_cast<int>(panelY + 119.0F),
        GRAY
    );

    /*
     * Qualité du précodage pour l'utilisateur 0
     */
    DrawText(
        "QUALITE POUR USER 0",
        static_cast<int>(panelX + 15.0F),
        static_cast<int>(panelY + 135.0F),
        20,
        DARKBLUE
    );

    /*
    * Angle réel de l'utilisateur par rapport au réseau
    */
    std::snprintf(
        value,
        sizeof(value),
        "%.1f deg",
        metrics.userAngleDeg
    );

    drawLabel(
        "Angle utilisateur",
        value,
        panelX,
        panelWidth,
        panelY + 174.0F
    );

    /*
    * Puissance de la référence ZF dans cette direction
    */
    std::snprintf(
        value,
        sizeof(value),
        "%.2f dB",
        metrics.referencePowerAtUserDb
    );

    drawLabel(
        "Puissance ZF",
        value,
        panelX,
        panelWidth,
        panelY + 201.0F
    );

    /*
    * Puissance de BISMO dans cette direction
    */

    std::snprintf(
        value,
        sizeof(value),
        "%.2f dB",
        metrics.bismoPowerAtUserDb
    );

    drawLabel(
        "Puissance BISMO",
        value,
        panelX,
        panelWidth,
        panelY + 228.0F
    );

    /*
    * Écart de puissance BISMO - ZF (on veut le plus proche de 0 dB)
    */

    std::snprintf(
        value,
        sizeof(value),
        "%+.2f dB",
        metrics.powerDifferenceAtUserDb
    );

    drawLabel(
        "Ecart BISMO-ZF",
        value,
        panelX,
        panelWidth,
        panelY + 255.0F
    );

    /*
     * Différence globale entre les diagrammes
     */
    std::snprintf(
        value,
        sizeof(value),
        "%.2f dB",
        metrics.patternRmseDb
    );

    drawLabel(
        "RMSE diagramme",
        value,
        panelX,
        panelWidth,
        panelY + 282.0F
    );
}

} // namespace INF8503::render