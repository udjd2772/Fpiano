#pragma once
#include "Core/Common.h"

namespace sfim {

/**
    First-order uniform-string inversion.

    Ideal flexible-string fundamental: fIdeal = (1 / 2L) * sqrt(T / mu).
    The analyzer reports the measured stiff-string fundamental fMeasured, with
    fMeasured = fIdeal * sqrt(1 + B). Therefore
    T = 4 * L^2 * fMeasured^2 * mu / (1 + B).

    Stiff-string approximation: B = pi^2 * E * I / (T * L^2),
    with circular-wire second moment I = pi*d^4/64.

    These equations do not model wound bass strings, duplex scaling, bridge
    mobility or nonuniform cores. Results are estimates, not direct measurements.
*/
struct StringPhysicsResult {
    bool tensionValid = false;
    bool modulusValid = false;
    double tensionN = 0.0;
    double effectiveYoungsModulusPa = 0.0;
    double predictedInharmonicity = 0.0;
    double relativeInharmonicityError = 0.0;
};

inline bool validStringGeometry(double lengthM, double linearDensityKgPerM) {
    return std::isfinite(lengthM) && std::isfinite(linearDensityKgPerM)
        && lengthM >= 0.05 && lengthM <= 2.5
        && linearDensityKgPerM >= 1.0e-5 && linearDensityKgPerM <= 0.05;
}

inline StringPhysicsResult solveStringPhysics(double f0, double inharmonicity,
                                               double speakingLengthM,
                                               double linearDensityKgPerM,
                                               double wireDiameterM,
                                               double suppliedYoungsModulusPa = 0.0) {
    StringPhysicsResult out;
    if (!std::isfinite(f0) || f0 < 5.0 || f0 > 16000.0
        || !std::isfinite(inharmonicity) || inharmonicity < 0.0 || inharmonicity > 0.05
        || !validStringGeometry(speakingLengthM, linearDensityKgPerM)) return out;

    const double idealFundamental = f0 / std::sqrt(1.0 + inharmonicity);
    const double tension = 4.0 * speakingLengthM * speakingLengthM
                         * idealFundamental * idealFundamental * linearDensityKgPerM;
    if (!std::isfinite(tension) || tension <= 0.0 || tension > 50000.0) return out;
    out.tensionN = tension;
    out.tensionValid = true;

    if (!std::isfinite(wireDiameterM) || wireDiameterM < 0.0001 || wireDiameterM > 0.01)
        return out;
    const double secondMoment = kPi * std::pow(wireDiameterM, 4.0) / 64.0;
    if (!std::isfinite(secondMoment) || secondMoment <= 0.0) return out;

    const double denominator = kPi * kPi * secondMoment;
    if (std::isfinite(suppliedYoungsModulusPa) && suppliedYoungsModulusPa >= 1.0e9
        && suppliedYoungsModulusPa <= 5.0e11) {
        const double predictedB = denominator * suppliedYoungsModulusPa
                                / (tension * speakingLengthM * speakingLengthM);
        if (std::isfinite(predictedB) && predictedB >= 0.0) {
            out.predictedInharmonicity = predictedB;
            out.relativeInharmonicityError = std::abs(predictedB - inharmonicity)
                                           / std::max(1.0e-8, inharmonicity);
            out.effectiveYoungsModulusPa = suppliedYoungsModulusPa;
            out.modulusValid = true;
        }
    } else if (inharmonicity > 0.0) {
        const double effectiveE = inharmonicity * tension * speakingLengthM * speakingLengthM / denominator;
        if (std::isfinite(effectiveE) && effectiveE >= 1.0e9 && effectiveE <= 5.0e11) {
            out.effectiveYoungsModulusPa = effectiveE;
            out.predictedInharmonicity = inharmonicity;
            out.modulusValid = true;
        }
    }
    return out;
}

} // namespace sfim
