#pragma once

#include <Eigen/Core>
#include <array>

namespace justeq
{
template <std::size_t In, std::size_t Out>
std::array<float, Out> denseLayer (const std::array<float, In>& input,
                                   const std::array<float, In * Out>& weights,
                                   const std::array<float, Out>& bias)
{
    using Matrix = Eigen::Matrix<float, Out, In, Eigen::RowMajor>;
    using Input = Eigen::Matrix<float, In, 1>;
    using Output = Eigen::Matrix<float, Out, 1>;
    std::array<float, Out> result;
    Eigen::Map<Output> values (result.data());
    values.noalias() = Eigen::Map<const Matrix> (weights.data()) * Eigen::Map<const Input> (input.data());
    values += Eigen::Map<const Output> (bias.data());
    return result;
}
} // namespace justeq
