#pragma once
#include "Core/Common.h"
#include <array>

namespace sfim {

/**
    Three-string unison reduced to its bridge-coupled normal modes.

    The strings are represented by a symmetric stiffness matrix whose diagonal
    contains each string's tuned frequency and whose graph-Laplacian term models
    weak energy transfer through a shared bridge. A Jacobi eigensolver is used
    because the matrix is only 2x2 or 3x3 and is built at note-on, never per sample.

    The returned weights are non-negative radiated-energy weights. With zero
    coupling, the modes reduce to the independent detuned strings. With equal
    strings and non-zero coupling, the common (in-phase) mode dominates the
    bridge output while anti-symmetric modes are ideally dark.
*/
struct CoupledStringModes {
    int count = 1;
    std::array<double, 3> frequency{440.0, 440.0, 440.0};
    std::array<double, 3> weight{1.0, 0.0, 0.0};
    std::array<double, 3> panOffset{0.0, 0.0, 0.0};

    static CoupledStringModes solve(double baseHz, int strings,
                                    double detuneCents, double bridgeCoupling) {
        CoupledStringModes out;
        baseHz = std::clamp(std::isfinite(baseHz) ? baseHz : 440.0, 1.0, 1.0e6);
        strings = std::clamp(strings, 1, 3);
        detuneCents = std::clamp(std::isfinite(detuneCents) ? detuneCents : 0.0, 0.0, 50.0);
        bridgeCoupling = std::clamp(std::isfinite(bridgeCoupling) ? bridgeCoupling : 0.0, 0.0, 0.02);
        out.count = strings;
        if (strings == 1) {
            out.frequency[0] = baseHz;
            out.weight[0] = 1.0;
            out.panOffset[0] = 0.0;
            return out;
        }

        double a[3][3]{};
        double v[3][3]{};
        std::array<double, 3> natural{};
        std::array<double, 3> position{};
        for (int i = 0; i < strings; ++i) {
            v[i][i] = 1.0;
            const double offset = strings == 2 ? (i == 0 ? -0.5 : 0.5) : double(i - 1);
            position[size_t(i)] = offset;
            natural[size_t(i)] = baseHz * std::pow(2.0, offset * detuneCents / 1200.0);
            const double ratio = natural[size_t(i)] / baseHz;
            a[i][i] = ratio * ratio;
        }

        // Every string couples through the bridge. The Laplacian has zero row
        // sum, so a perfectly symmetric unison common mode is not detuned.
        for (int i = 0; i < strings; ++i) {
            for (int j = i + 1; j < strings; ++j) {
                a[i][i] += bridgeCoupling;
                a[j][j] += bridgeCoupling;
                a[i][j] -= bridgeCoupling;
                a[j][i] -= bridgeCoupling;
            }
        }

        // Cyclic Jacobi diagonalization for a real symmetric matrix.
        for (int sweep = 0; sweep < 24; ++sweep) {
            double largest = 0.0;
            for (int p = 0; p < strings; ++p) {
                for (int q = p + 1; q < strings; ++q) {
                    const double apq = a[p][q];
                    largest = std::max(largest, std::abs(apq));
                    if (std::abs(apq) < 1.0e-15) continue;
                    const double theta = 0.5 * std::atan2(2.0 * apq, a[q][q] - a[p][p]);
                    const double c = std::cos(theta), s = std::sin(theta);
                    const double app = a[p][p], aqq = a[q][q];
                    a[p][p] = c * c * app - 2.0 * s * c * apq + s * s * aqq;
                    a[q][q] = s * s * app + 2.0 * s * c * apq + c * c * aqq;
                    a[p][q] = a[q][p] = 0.0;
                    for (int k = 0; k < strings; ++k) {
                        if (k == p || k == q) continue;
                        const double akp = a[k][p], akq = a[k][q];
                        a[k][p] = a[p][k] = c * akp - s * akq;
                        a[k][q] = a[q][k] = s * akp + c * akq;
                    }
                    for (int k = 0; k < strings; ++k) {
                        const double vkp = v[k][p], vkq = v[k][q];
                        v[k][p] = c * vkp - s * vkq;
                        v[k][q] = s * vkp + c * vkq;
                    }
                }
            }
            if (largest < 1.0e-13) break;
        }

        // Sort eigenmodes by frequency while preserving their eigenvectors.
        std::array<int, 3> order{0, 1, 2};
        // Fixed-size insertion sort avoids a generic library sort on a runtime
        // subrange and keeps compilers' static bounds analysis straightforward.
        for (int i = 1; i < strings; ++i) {
            const int value = order[size_t(i)];
            int j = i;
            while (j > 0 && a[value][value] < a[order[size_t(j - 1)]][order[size_t(j - 1)]]) {
                order[size_t(j)] = order[size_t(j - 1)];
                --j;
            }
            order[size_t(j)] = value;
        }
        double weightSum = 0.0;
        for (int mode = 0; mode < strings; ++mode) {
            const int eig = order[size_t(mode)];
            const double eigenvalue = std::max(1.0e-12, a[eig][eig]);
            out.frequency[size_t(mode)] = baseHz * std::sqrt(eigenvalue);
            double bridgeProjection = 0.0;
            double spatialMoment = 0.0;
            for (int string = 0; string < strings; ++string) {
                const double component = v[string][eig];
                bridgeProjection += component;
                spatialMoment += component * component * position[size_t(string)];
            }
            const double radiated = bridgeProjection * bridgeProjection;
            out.weight[size_t(mode)] = radiated;
            out.panOffset[size_t(mode)] = spatialMoment;
            weightSum += radiated;
        }
        if (weightSum <= 1.0e-18) {
            for (int mode = 0; mode < strings; ++mode) out.weight[size_t(mode)] = 1.0 / strings;
        } else {
            for (int mode = 0; mode < strings; ++mode) out.weight[size_t(mode)] /= weightSum;
        }
        for (int mode = strings; mode < 3; ++mode) {
            out.frequency[size_t(mode)] = baseHz;
            out.weight[size_t(mode)] = 0.0;
            out.panOffset[size_t(mode)] = 0.0;
        }
        return out;
    }
};

} // namespace sfim
