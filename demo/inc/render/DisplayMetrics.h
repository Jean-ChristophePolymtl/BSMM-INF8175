#pragma once

#include <cstdint>
#include <vector>

#include <raylib.h>
#include "model/User.h"

namespace INF8503::render {

struct DisplayMetrics {
    bool qdmaOnline = false;

    double hardwareLatencyUs = 0.0;
    double totalLatencyMs = 0.0;

    float userAngleDeg = 0.0F;
    float referencePowerAtUserDb = 0.0F;
    float bismoPowerAtUserDb = 0.0F;
    float powerDifferenceAtUserDb = 0.0F;
    float patternRmseDb = 0.0F;
};

/*
 * Convertit un nombre de cycles en latence matérielle
 */
void updateHardwareLatency(
    DisplayMetrics &metrics,
    std::uint64_t cycles,
    double clockFrequencyHz
);

/*
 * Compare le diagramme BISMO avec le diagramme ZF/SVD
 */
void updateQualityMetrics(
    DisplayMetrics &metrics,
    const std::vector<float> &referencePowerDb,
    const std::vector<float> &bismoPowerDb,
    const model::User &user
);

/*
 * Dessine le panneau de métriques
 */
void drawMetricsPanel(
    const DisplayMetrics &metrics
);

} // namespace INF8503::render