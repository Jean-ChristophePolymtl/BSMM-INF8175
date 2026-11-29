#include "Application.h"
#include "render/DisplayMetrics.h"

#include <cmath>
#include <iostream>
#include <vector>
#include <chrono>

namespace INF8503::qdma {

bool calculateTransformer(
    const Eigen::MatrixXcf &channelMatrix,
    Eigen::MatrixXcf &precodingMatrix
);

} // namespace INF8503::qdma


namespace INF8503::app {

namespace {

constexpr int kDisplayedUser = 0;
constexpr float kPatternScale = 200.0F;

Vector2 characterController(const Vector2 &userPosition)
{
    Vector2 direction{0.0F, 0.0F};
    constexpr float playerSpeed = 150.0F;

    if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP)) {
        direction.y -= 1.0F;
    }

    if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN)) {
        direction.y += 1.0F;
    }

    if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT)) {
        direction.x -= 1.0F;
    }

    if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT)) {
        direction.x += 1.0F;
    }

    /*
     * Empêche un déplacement diagonal plus rapide
     */
    if (Vector2Length(direction) > 0.0F) {
        direction = Vector2Normalize(direction);
    }

    const float deltaTime = GetFrameTime();

    return Vector2{
        userPosition.x + direction.x * playerSpeed * deltaTime,
        userPosition.y + direction.y * playerSpeed * deltaTime
    };
}


/*
 * Détermine si l'utilisateur a réellement bougé
 * Cela évite de lancer une inférence QDMA à chaque image
 */
bool positionsDiffer(const Vector2 &first, const Vector2 &second)
{
    constexpr float epsilon = 1.0e-4F;

    return
        std::abs(first.x - second.x) > epsilon ||
        std::abs(first.y - second.y) > epsilon;
}

} // namespace


void run()
{
    INF8503::render::DisplayMetrics metrics;

    INF8503::model::AntennaArray array;

    /*
     * Réseau uniforme rectangulaire de 4 x 4 antennes
     * Les antennes sont espacées physiquement de lambda/2
     */
    array.createUniformRectangularArray(
        INF8503::constants::CENTER.x,
        INF8503::constants::CENTER.y,
        4,
        4,
        INF8503::constants::LAMBDA / 2.0
    );

    /*
     * Création des quatre utilisateurs
     */
    std::vector<INF8503::model::User> users(4);

    users[0].setPositionPolar(20.0F, 20.0F);
    users[1].setPositionPolar(20.0F, 60.0F);
    users[2].setPositionPolar(20.0F, 120.0F);
    users[3].setPositionPolar(20.0F, 160.0F);

    Eigen::MatrixXcf channelMatrix;
    Eigen::MatrixXcf referencePrecodingMatrix;
    Eigen::MatrixXcf bismoPrecodingMatrix;

    std::vector<float> referencePowerDB;
    std::vector<float> bismoPowerDB;

    bool bismoAvailable = false;

    /*
     * Recalcule les deux diagrammes de rayonnement à partir de la même matrice de canal
     */
    const auto updatePatterns = [&]() {channelMatrix = INF8503::model::calculateChannelMatrix(array,users);

        /*
         * Précodage logiciel de référence par ZF/SVD
         */
        referencePrecodingMatrix = INF8503::model::calculateZFSVD(channelMatrix);
        const Eigen::MatrixXcf referenceConjugate = referencePrecodingMatrix.conjugate();
        const auto referencePhasedArray = INF8503::model::applyPrecode(referenceConjugate, array.getAntennaArray());

        /*
         * On affiche le diagramme associé à l'utilisateur qui peut être déplacé, soit users[0]
         */
        const std::vector<float> referencePower = INF8503::sim::calculatePower(referencePhasedArray[kDisplayedUser]);
        referencePowerDB = INF8503::math::powerVectorToDB(referencePower);

        /*
         * Exécution du Transformer BISMO sur le FPGA
         */

        const auto inferenceStart = std::chrono::steady_clock::now();

        bismoAvailable = INF8503::qdma::calculateTransformer(channelMatrix, bismoPrecodingMatrix);

        const auto inferenceEnd = std::chrono::steady_clock::now();
        metrics.totalLatencyMs = std::chrono::duration<double, std::milli>(inferenceEnd - inferenceStart).count();
        metrics.qdmaOnline = bismoAvailable;

        INF8503::render::updateHardwareLatency(metrics, 6745, 100000000.0);

        if (!bismoAvailable) {
            std::cerr
                << "Transformer QDMA failed; "
                << "hiding BISMO pattern\n";

            bismoPowerDB.clear();
            return;
        }

        const Eigen::MatrixXcf bismoConjugate = bismoPrecodingMatrix.conjugate();
        const auto bismoPhasedArray = INF8503::model::applyPrecode(bismoConjugate, array.getAntennaArray());
        const std::vector<float> bismoPower = INF8503::sim::calculatePower(bismoPhasedArray[kDisplayedUser]);

        bismoPowerDB = INF8503::math::powerVectorToDB(bismoPower);

        INF8503::render::updateQualityMetrics(metrics, referencePowerDB, bismoPowerDB, users[kDisplayedUser]);
    };

    InitWindow(
        INF8503::constants::SCREEN_WIDTH,
        INF8503::constants::SCREEN_HEIGHT,
        INF8503::constants::WINDOW_NAME.c_str()
    );

    SetTargetFPS(
        INF8503::constants::TARGET_FPS
    );

    /*
     * Premier calcul avant l'affichage de la première image
     */
    updatePatterns();

    while (!WindowShouldClose()) {
        const Vector2 oldPosition{ users[kDisplayedUser].getX(), users[kDisplayedUser].getY() };

        const Vector2 newPosition = characterController(oldPosition);

        /*
         * Une nouvelle inférence est lancée uniquement lorsque l'utilisateur a bougé
         */
        if (positionsDiffer(oldPosition, newPosition)) {
            users[kDisplayedUser].setPosition(Eigen::Vector2f{ newPosition.x, newPosition.y });
            updatePatterns();
        }

        BeginDrawing();

        ClearBackground(RAYWHITE);

        /*
         * Référence ZF/SVD en bleu
         */
        if (!referencePowerDB.empty()) {
            INF8503::render::drawPowerPatternDB(referencePowerDB, kPatternScale, BLUE);
        }

        /*
         * Transformer BISMO sur FPGA en orange
         */
        if (bismoAvailable && !bismoPowerDB.empty()) {
            INF8503::render::drawPowerPatternDB(bismoPowerDB, kPatternScale, ORANGE);
        }

        /*
         * Dessiner les antennes et les users par-dessus les diagrammes de rayonnement
         */
        INF8503::render::drawAntennaArray(array);
        INF8503::render::drawUser(users[kDisplayedUser], kPatternScale);

        /*
         * Légende
         */

        DrawRectangle(10, 10, 270, 65, Fade(LIGHTGRAY, 0.35F));

        DrawLineEx(Vector2{20.0F, 27.0F},Vector2{50.0F, 27.0F},3.0F, BLUE);
        DrawText("ZF reference", 60, 18, 18, BLACK);

        DrawLineEx(Vector2{20.0F, 53.0F}, Vector2{50.0F, 53.0F}, 3.0F, ORANGE);
        DrawText("Transformer BISMO FPGA", 60, 44, 18, BLACK);

        if (!bismoAvailable) {
            DrawText("QDMA unavailable", 20, 70, 18, RED);
        }

         /*
         * Panneau des métriques
         */
        INF8503::render::drawMetricsPanel(metrics);

        EndDrawing();
    }

    CloseWindow();
}

} // namespace INF8503::app