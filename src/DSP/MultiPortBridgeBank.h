#pragma once
#include "Profiles/InstrumentProfile.h"
#include "Core/Common.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace sfim {

/**
    Allocation-free reciprocal multi-port bridge mobility realization.

    For each retained mode r:
      m q'' + c q' + k q = sum_i(phi[r,i] * F_i)
      V_i = sum_r(phi[r,i] * q'_r)

    Thus H_ij == H_ji by construction. Positive modal mass, damping and
    stiffness make every retained oscillator passive. A bilinear/Tustin update
    is precomputed off the audio thread. Inputs are force (N), outputs velocity
    (m/s); this is not a drop-in audio coloration filter.
*/
class MultiPortBridgeBank {
public:
    static constexpr int kMaxPorts = kMaxCoupledBridgePorts;
    static constexpr int kMaxModes = kMaxCoupledBridgeModes;

    void configure(const CoupledBridgeModel& model, double sampleRate) {
        clear();
        requestedPortCount_ = std::clamp(model.portCount, 0, kMaxPorts);
        if (!std::isfinite(sampleRate) || sampleRate < 8000.0 || sampleRate > 768000.0
            || model.source <= 0 || model.portCount < 2 || model.portCount > kMaxPorts
            || model.ports.size() != size_t(model.portCount) || model.modes.empty()
            || model.modes.size() > kMaxModes) return;

        for (const auto& source : model.modes) {
            if (!std::isfinite(double(source.hz)) || !std::isfinite(double(source.q))
                || !std::isfinite(double(source.effectiveMassKg))
                || !std::isfinite(double(source.dampingNsPerM))
                || !std::isfinite(double(source.stiffnessNPerM))
                || source.hz < 10.0f || source.hz > float(sampleRate * 0.45)
                || source.q < 0.5f || source.q > 500.0f
                || source.effectiveMassKg <= 1.0e-9f || source.dampingNsPerM <= 0.0f
                || source.stiffnessNPerM <= 0.0f) return;
            float maxPhi = 0.0f;
            for (int p = 0; p < model.portCount; ++p) {
                const float phi = source.participation[size_t(p)];
                if (!std::isfinite(double(phi)) || std::abs(phi) > 1.0f) return;
                maxPhi = std::max(maxPhi, std::abs(phi));
            }
            if (maxPhi < 0.99f || maxPhi > 1.01f) return;
        }

        portCount_ = model.portCount;
        const double h = 1.0 / sampleRate;
        for (const auto& source : model.modes) {
            auto& mode = modes_[size_t(modeCount_)];
            const double mass = source.effectiveMassKg;
            const double omega = 2.0 * kPi * double(source.hz);
            const double dampingPerMass = double(source.dampingNsPerM) / mass;
            const double alpha = 0.5 * h * dampingPerMass;
            const double beta = 0.25 * h * h * omega * omega;
            const double det = 1.0 + alpha + beta;
            if (!std::isfinite(det) || det <= 0.0) { clear(); return; }

            // Exact bilinear/Tustin state transition for x=[q,v].
            // (I-hA/2)^-1(I+hA/2), with the trapezoidal force input.
            mode.a11 = (1.0 + alpha - beta) / det;
            mode.a12 = h / det;
            mode.a21 = -h * omega * omega / det;
            mode.a22 = (1.0 - alpha - beta) / det;
            mode.bq = (h * h / (2.0 * mass)) / det;
            mode.bv = (h / mass) / det;
            for (int p = 0; p < portCount_; ++p)
                mode.phi[size_t(p)] = double(source.participation[size_t(p)]);
            ++modeCount_;
        }
        // The interval-average velocity has a direct force feedthrough under
        // Tustin: D_ij = sum_r 0.5 * b_v,r * phi_ri * phi_rj.
        // It is symmetric positive semidefinite and is used by the passive
        // Thevenin termination solver below.
        feedthrough_ = {};
        for (int m = 0; m < modeCount_; ++m) {
            const auto& mode = modes_[size_t(m)];
            for (int i = 0; i < portCount_; ++i)
                for (int j = 0; j < portCount_; ++j)
                    feedthrough_[size_t(i)][size_t(j)] += 0.5 * mode.bv
                        * mode.phi[size_t(i)] * mode.phi[size_t(j)];
        }
        configured_ = modeCount_ > 0;
    }

    /** forcePorts/outputPorts contain portCount() pointers, each with samples values. */
    void process(const double* const* forcePorts, double* const* velocityPorts, int samples) {
        if (samples <= 0 || velocityPorts == nullptr) return;
        if (!configured_ || forcePorts == nullptr) {
            for (int p = 0; p < requestedPortCount_; ++p)
                if (velocityPorts[p]) std::fill_n(velocityPorts[p], samples, 0.0);
            return;
        }
        std::array<double, kMaxPorts> force{};
        std::array<double, kMaxPorts> velocity{};
        for (int n = 0; n < samples; ++n) {
            for (int p = 0; p < portCount_; ++p) {
                const double* input = forcePorts[p];
                const double value = input ? input[n] : 0.0;
                force[size_t(p)] = std::isfinite(value) ? value : 0.0;
                velocity[size_t(p)] = 0.0;
            }
            for (int m = 0; m < modeCount_; ++m) {
                auto& mode = modes_[size_t(m)];
                double generalizedForce = 0.0;
                for (int p = 0; p < portCount_; ++p)
                    generalizedForce += mode.phi[size_t(p)] * force[size_t(p)];
                const double previousVelocity = mode.v;
                const double q = mode.a11 * mode.q + mode.a12 * mode.v + mode.bq * generalizedForce;
                const double v = mode.a21 * mode.q + mode.a22 * mode.v + mode.bv * generalizedForce;
                mode.q = std::isfinite(q) ? q : 0.0;
                mode.v = std::isfinite(v) ? v : 0.0;
                // The force is held over this sample interval. Return the
                // trapezoidal interval-average velocity, not the endpoint
                // velocity, so discrete port work F * v * dt is power-conjugate
                // to the same Tustin state update.
                const double intervalVelocity = 0.5 * (previousVelocity + mode.v);
                for (int p = 0; p < portCount_; ++p)
                    velocity[size_t(p)] += mode.phi[size_t(p)] * intervalVelocity;
            }
            for (int p = 0; p < portCount_; ++p)
                if (velocityPorts[p]) velocityPorts[p][n] = std::isfinite(velocity[size_t(p)]) ? velocity[size_t(p)] : 0.0;
        }
    }

    /**
        Bidirectional passive connection to Thevenin string-velocity sources.

        freeVelocity[p] is the calibrated no-load string endpoint velocity (m/s).
        sourceImpedance[p] is the positive mechanical source impedance (N s/m).
        The bridge and string boundary share one loaded velocity. The bridge force
        is solved implicitly from F = Zs * (Vfree - Vbridge), using the exact
        Tustin interval-average output. This closes the port boundary without a
        sample of artificial feedback delay.

        The fixed-size Cholesky solve is performed once per block because source
        impedances are constant within that block. No allocation or locking occurs.
    */
    bool processTerminated(const double* const* freeVelocityPorts,
                           const double* sourceImpedance,
                           double* const* loadedVelocityPorts,
                           double* const* bridgeForcePorts,
                           int samples) {
        if (samples <= 0 || loadedVelocityPorts == nullptr) return false;
        if (!configured_ || freeVelocityPorts == nullptr || sourceImpedance == nullptr) {
            for (int p = 0; p < requestedPortCount_; ++p) {
                if (loadedVelocityPorts[p]) std::fill_n(loadedVelocityPorts[p], samples, 0.0);
                if (bridgeForcePorts && bridgeForcePorts[p]) std::fill_n(bridgeForcePorts[p], samples, 0.0);
            }
            return false;
        }

        const auto zeroOutputs = [&]() {
            for (int p = 0; p < portCount_; ++p) {
                if (loadedVelocityPorts[p]) std::fill_n(loadedVelocityPorts[p], samples, 0.0);
                if (bridgeForcePorts && bridgeForcePorts[p]) std::fill_n(bridgeForcePorts[p], samples, 0.0);
            }
        };
        std::array<double, kMaxPorts> sqrtZ{};
        bool impedanceChanged = !solveCacheValid_;
        for (int p = 0; p < portCount_; ++p) {
            const double z = sourceImpedance[p];
            if (!std::isfinite(z) || z < 0.0 || z > 1.0e12) {
                zeroOutputs();
                return false;
            }
            sqrtZ[size_t(p)] = std::sqrt(z);
            if (!solveCacheValid_ || z != cachedSourceImpedance_[size_t(p)])
                impedanceChanged = true;
            if (freeVelocityPorts[p]) {
                for (int n = 0; n < samples; ++n) {
                    if (!std::isfinite(freeVelocityPorts[p][n])) {
                        zeroOutputs();
                        return false;
                    }
                }
            }
        }

        // Cache the port force map for a stable source-impedance configuration:
        // F = sqrt(Z) * (I + sqrt(Z) D sqrt(Z))^-1 * sqrt(Z) * (Vfree - Vstate).
        // The small SPD factorization is paid only when the active voice set changes,
        // not for each audio chunk. The audio sample loop then performs one dense
        // fixed-size matrix/vector product with no allocation or lock.
        if (impedanceChanged) {
            std::array<std::array<double, kMaxPorts>, kMaxPorts> lower{};
            for (int i = 0; i < portCount_; ++i) {
                for (int j = 0; j <= i; ++j) {
                    double value = (i == j ? 1.0 : 0.0)
                        + sqrtZ[size_t(i)] * feedthrough_[size_t(i)][size_t(j)] * sqrtZ[size_t(j)];
                    for (int k = 0; k < j; ++k)
                        value -= lower[size_t(i)][size_t(k)] * lower[size_t(j)][size_t(k)];
                    if (i == j) {
                        if (!std::isfinite(value) || value <= 1.0e-14) { zeroOutputs(); return false; }
                        lower[size_t(i)][size_t(j)] = std::sqrt(value);
                    } else {
                        lower[size_t(i)][size_t(j)] = value / lower[size_t(j)][size_t(j)];
                    }
                }
            }

            forceGain_ = {};
            for (int column = 0; column < portCount_; ++column) {
                std::array<double, kMaxPorts> y{}, x{};
                // Forward substitution: L y = e_column.
                for (int i = 0; i < portCount_; ++i) {
                    double value = (i == column ? 1.0 : 0.0);
                    for (int j = 0; j < i; ++j)
                        value -= lower[size_t(i)][size_t(j)] * y[size_t(j)];
                    y[size_t(i)] = value / lower[size_t(i)][size_t(i)];
                }
                // Back substitution: L^T x = y.
                for (int i = portCount_ - 1; i >= 0; --i) {
                    double value = y[size_t(i)];
                    for (int j = i + 1; j < portCount_; ++j)
                        value -= lower[size_t(j)][size_t(i)] * x[size_t(j)];
                    x[size_t(i)] = value / lower[size_t(i)][size_t(i)];
                }
                for (int row = 0; row < portCount_; ++row)
                    forceGain_[size_t(row)][size_t(column)] = sqrtZ[size_t(row)]
                        * x[size_t(row)] * sqrtZ[size_t(column)];
            }
            for (int p = 0; p < portCount_; ++p)
                cachedSourceImpedance_[size_t(p)] = sourceImpedance[p];
            solveCacheValid_ = true;
        }

        std::array<double, kMaxPorts> stateVelocity{};
        std::array<double, kMaxPorts> rhs{};
        std::array<double, kMaxPorts> force{};
        std::array<double, kMaxPorts> velocity{};
        for (int n = 0; n < samples; ++n) {
            stateVelocity.fill(0.0);
            rhs.fill(0.0);
            force.fill(0.0);
            velocity.fill(0.0);

            // Free response of the bridge state over this sample interval.
            for (int m = 0; m < modeCount_; ++m) {
                const auto& mode = modes_[size_t(m)];
                const double nextV = mode.a21 * mode.q + mode.a22 * mode.v;
                const double intervalV = 0.5 * (mode.v + nextV);
                for (int p = 0; p < portCount_; ++p)
                    stateVelocity[size_t(p)] += mode.phi[size_t(p)] * intervalV;
            }

            for (int p = 0; p < portCount_; ++p) {
                const double u = freeVelocityPorts[p] ? freeVelocityPorts[p][n] : 0.0;
                rhs[size_t(p)] = u - stateVelocity[size_t(p)];
            }
            for (int row = 0; row < portCount_; ++row) {
                double value = 0.0;
                for (int column = 0; column < portCount_; ++column)
                    value += forceGain_[size_t(row)][size_t(column)] * rhs[size_t(column)];
                force[size_t(row)] = value;
            }
            // Compute the boundary velocity using the same feedthrough used in
            // the implicit solve. The returned velocity is shared by string and bridge.
            for (int i = 0; i < portCount_; ++i) {
                double value = stateVelocity[size_t(i)];
                for (int j = 0; j < portCount_; ++j)
                    value += feedthrough_[size_t(i)][size_t(j)] * force[size_t(j)];
                velocity[size_t(i)] = std::isfinite(value) ? value : 0.0;
                if (loadedVelocityPorts[i]) loadedVelocityPorts[i][n] = velocity[size_t(i)];
                if (bridgeForcePorts && bridgeForcePorts[i]) bridgeForcePorts[i][n] = force[size_t(i)];
            }

            for (int m = 0; m < modeCount_; ++m) {
                auto& mode = modes_[size_t(m)];
                double generalizedForce = 0.0;
                for (int p = 0; p < portCount_; ++p)
                    generalizedForce += mode.phi[size_t(p)] * force[size_t(p)];
                const double q = mode.a11 * mode.q + mode.a12 * mode.v + mode.bq * generalizedForce;
                const double v = mode.a21 * mode.q + mode.a22 * mode.v + mode.bv * generalizedForce;
                if (!std::isfinite(q) || !std::isfinite(v)) { zeroOutputs(); reset(); return false; }
                mode.q = q;
                mode.v = v;
            }
        }
        return true;
    }

    void reset() {
        for (auto& mode : modes_) { mode.q = 0.0; mode.v = 0.0; }
    }
    void clear() {
        modes_ = {};
        feedthrough_ = {};
        forceGain_ = {};
        cachedSourceImpedance_ = {};
        solveCacheValid_ = false;
        modeCount_ = 0;
        portCount_ = 0;
        requestedPortCount_ = 0;
        configured_ = false;
    }
    int portCount() const { return configured_ ? portCount_ : 0; }
    int modeCount() const { return configured_ ? modeCount_ : 0; }
    bool configured() const { return configured_; }
    bool hasState(double energyThreshold = 1.0e-20) const {
        if (!configured_) return false;
        for (int i = 0; i < modeCount_; ++i) {
            const auto& mode = modes_[size_t(i)];
            const double energy = 0.5 * mode.v * mode.v
                                + 0.5 * mode.q * mode.q;
            if (std::isfinite(energy) && energy > energyThreshold) return true;
        }
        return false;
    }

private:
    struct StateMode {
        double a11 = 1.0, a12 = 0.0, a21 = 0.0, a22 = 1.0;
        double bq = 0.0, bv = 0.0;
        double q = 0.0, v = 0.0;
        std::array<double, kMaxPorts> phi{};
    };
    std::array<StateMode, kMaxModes> modes_{};
    std::array<std::array<double, kMaxPorts>, kMaxPorts> feedthrough_{};
    std::array<std::array<double, kMaxPorts>, kMaxPorts> forceGain_{};
    std::array<double, kMaxPorts> cachedSourceImpedance_{};
    bool solveCacheValid_ = false;
    int modeCount_ = 0;
    int portCount_ = 0;
    int requestedPortCount_ = 0;
    bool configured_ = false;
};

} // namespace sfim
