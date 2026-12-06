#include "quadwild_core_internal.h"

#include <highs/Highs.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace qiewer::preview::optimize::detail::quadwild {
namespace {

struct LinearRow final {
    double lower = 0.0;
    double upper = 0.0;
    std::map<HighsInt, double> coefficients;
};

struct CancelContext final {
    const OptimizeCancelFn* cancelled = nullptr;
};

void SetError(std::wstring& error, const wchar_t* message) {
    error = message;
}

bool IsCancelled(const OptimizeCancelFn& cancelled) {
    return cancelled && cancelled();
}

bool CheckedAdd(std::uint64_t left, std::uint64_t right, std::uint64_t& result) {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) {
        return false;
    }
    result = left + right;
    return true;
}

void AddCoefficient(LinearRow& row, HighsInt column, double coefficient) {
    row.coefficients[column] += coefficient;
}

LinearRow MakeRow(double lower, double upper) {
    LinearRow row;
    row.lower = lower;
    row.upper = upper;
    return row;
}

void AddSideCoefficients(LinearRow& row, const std::vector<OrientedArc>& side,
                         double sign) {
    for (const OrientedArc& use : side) {
        AddCoefficient(row, static_cast<HighsInt>(use.arc), sign);
    }
}

void AppendRow(std::vector<LinearRow>& rows, LinearRow&& row) {
    for (auto it = row.coefficients.begin(); it != row.coefficients.end();) {
        if (it->second == 0.0) {
            it = row.coefficients.erase(it);
        } else {
            ++it;
        }
    }
    rows.push_back(std::move(row));
}

void InterruptIfCancelled(int, const std::string&,
                          const HighsCallbackOutput*, HighsCallbackInput* input,
                          void* userData) {
    const auto* context = static_cast<const CancelContext*>(userData);
    if (input != nullptr && context != nullptr && context->cancelled != nullptr &&
        IsCancelled(*context->cancelled)) {
        input->user_interrupt = true;
    }
}

bool RoundToUInt32(double value, std::uint32_t& result) {
    if (!std::isfinite(value)) {
        return false;
    }
    const double rounded = std::round(value);
    if (std::abs(value - rounded) > 1.0e-6 || rounded < 0.0 ||
        rounded > static_cast<double>(UINT32_MAX)) {
        return false;
    }
    result = static_cast<std::uint32_t>(rounded);
    return true;
}

bool HiGHSOk(HighsStatus status) {
    return status == HighsStatus::kOk;
}

} // namespace

bool SolveSubdivisions(const SubdivisionProblem& problem,
                       const SubdivisionOptions& options,
                       SubdivisionResult& output, std::wstring& error,
                       const OptimizeCancelFn& cancelled) {
    try {
        if (IsCancelled(cancelled)) {
            SetError(error, L"Subdivision solving was cancelled before model construction.");
            return false;
        }
        if (problem.arcs.empty() || problem.patches.empty()) {
            SetError(error, L"Subdivision solving requires arcs and patch constraints.");
            return false;
        }
        if (!std::isfinite(problem.targetEdgeLength) ||
            problem.targetEdgeLength <= 0.0 || options.maxArcSegments == 0u ||
            options.maxVariables == 0u || options.maxRows == 0u ||
            options.maxNonzeros == 0u || options.maxNodes == 0u ||
            options.maxNodes > static_cast<std::uint64_t>(
                std::numeric_limits<HighsInt>::max()) ||
            !std::isfinite(options.timeLimitSeconds) ||
            options.timeLimitSeconds <= 0.0) {
            SetError(error, L"Subdivision solver options or target edge length are invalid.");
            return false;
        }

        const std::size_t arcCount = problem.arcs.size();
        if (arcCount > UINT32_MAX || arcCount > options.maxVariables ||
            arcCount > options.maxRows / 2u ||
            arcCount > options.maxNonzeros / 4u ||
            problem.patches.size() > options.maxRows / 6u ||
            arcCount > static_cast<std::size_t>(std::numeric_limits<HighsInt>::max())) {
            SetError(error, L"The subdivision model exceeds its arc or variable budget.");
            return false;
        }

        std::vector<std::uint32_t> arcLower(arcCount);
        std::vector<std::uint32_t> arcUpper(arcCount);
        std::vector<double> targetSegments(arcCount);
        std::vector<double> modelTargets(arcCount);
        std::vector<std::uint8_t> referencedArcs(arcCount, 0u);
        double maxWeight = 0.0;

        for (std::size_t i = 0; i < arcCount; ++i) {
            if ((i & 0xffu) == 0u && IsCancelled(cancelled)) {
                SetError(error, L"Subdivision solving was cancelled during arc validation.");
                return false;
            }
            const ArcTarget& arc = problem.arcs[i];
            if (!std::isfinite(arc.length) || arc.length <= 0.0 ||
                !std::isfinite(arc.weight) || arc.weight <= 0.0 ||
                arc.minSegments == 0u) {
                SetError(error, L"Each arc requires finite geometry, positive weight, and a positive minimum count.");
                return false;
            }
            const std::uint32_t upper = arc.maxSegments == 0u
                ? options.maxArcSegments
                : std::min(arc.maxSegments, options.maxArcSegments);
            if (arc.minSegments > upper) {
                SetError(error, L"An arc minimum segment count exceeds its configured maximum.");
                return false;
            }

            const double idealRatio = arc.length / problem.targetEdgeLength;
            if (!std::isfinite(idealRatio)) {
                SetError(error, L"An arc ideal segment count is outside the numeric range.");
                return false;
            }
            const double ideal = std::max(1.0, std::round(idealRatio));
            const double lower = static_cast<double>(arc.minSegments);
            const double upperAsDouble = static_cast<double>(upper);

            arcLower[i] = arc.minSegments;
            arcUpper[i] = upper;
            targetSegments[i] = ideal;
            // Clipping to a variable's bounds changes the absolute-deviation
            // objective only by a constant and keeps the MILP numerically bounded.
            modelTargets[i] = std::min(upperAsDouble, std::max(lower, ideal));
            maxWeight = std::max(maxWeight, arc.weight);
        }

        struct PatchBounds final {
            std::vector<std::uint64_t> sideUpper;
            std::size_t sectorOffset = std::numeric_limits<std::size_t>::max();
        };
        std::vector<PatchBounds> patchBounds(problem.patches.size());
        std::size_t sectorCount = 0u;
        std::uint64_t sideRowCount = 0u;
        std::uint64_t patchConstraintRowCount = 0u;
        std::uint64_t nonzeroBudgetUsed = 4u * static_cast<std::uint64_t>(arcCount);

        for (std::size_t p = 0; p < problem.patches.size(); ++p) {
            if (IsCancelled(cancelled)) {
                SetError(error, L"Subdivision solving was cancelled during patch validation.");
                return false;
            }
            const PatchSides& patch = problem.patches[p];
            const std::size_t sideCount = patch.sides.size();
            if (sideCount != 3u && sideCount != 4u &&
                sideCount != 5u && sideCount != 6u) {
                SetError(error, L"Subdivision patches must have 3, 4, 5, or 6 logical sides.");
                return false;
            }
            PatchBounds& bounds = patchBounds[p];
            bounds.sideUpper.resize(sideCount, 0u);
            const std::uint64_t patchRows = sideCount == 4u ? 6u : 2u * sideCount;
            if (2u * arcCount + sideRowCount + patchConstraintRowCount + patchRows > options.maxRows) {
                SetError(error, L"The subdivision model exceeds its row budget.");
                return false;
            }
            if (sideCount != 4u &&
                (!CheckedAdd(nonzeroBudgetUsed, 2u * sideCount, nonzeroBudgetUsed) ||
                 nonzeroBudgetUsed > options.maxNonzeros)) {
                SetError(error, L"The subdivision model exceeds its matrix-entry budget.");
                return false;
            }
            for (std::size_t s = 0; s < sideCount; ++s) {
                if (patch.sides[s].empty()) {
                    SetError(error, L"A logical patch side must contain at least one canonical subarc.");
                    return false;
                }
                // Each subarc contributes to a side limit and one equality.
                // Budget before reserving duplicate detection or constructing rows.
                if (patch.sides[s].size() >
                    (options.maxNonzeros - nonzeroBudgetUsed) / 2u) {
                    SetError(error, L"The subdivision model exceeds its matrix-entry budget.");
                    return false;
                }
                nonzeroBudgetUsed += 2u * patch.sides[s].size();
                std::uint64_t sideLower = 0u;
                std::uint64_t sideUpper = 0u;
                std::vector<std::uint32_t> sideArcIds;
                sideArcIds.reserve(patch.sides[s].size());
                for (const OrientedArc& use : patch.sides[s]) {
                    if ((sideArcIds.size() & 0xffu) == 0u && IsCancelled(cancelled)) {
                        SetError(error, L"Subdivision solving was cancelled during subarc validation.");
                        return false;
                    }
                    if (use.arc >= arcCount) {
                        SetError(error, L"A logical patch side references an unknown canonical arc.");
                        return false;
                    }
                    sideArcIds.push_back(use.arc);
                    referencedArcs[use.arc] = 1u;
                    if (!CheckedAdd(sideLower, arcLower[use.arc], sideLower) ||
                        !CheckedAdd(sideUpper, arcUpper[use.arc], sideUpper)) {
                        SetError(error, L"Logical side segment bounds overflow 64-bit arithmetic.");
                        return false;
                    }
                }
                std::sort(sideArcIds.begin(), sideArcIds.end());
                if (std::adjacent_find(sideArcIds.begin(), sideArcIds.end()) != sideArcIds.end()) {
                    SetError(error, L"A logical side cannot contain the same canonical arc twice.");
                    return false;
                }
                if (sideLower > UINT32_MAX) {
                    SetError(error, L"A logical side minimum exceeds the template's 32-bit segment range.");
                    return false;
                }
                bounds.sideUpper[s] = sideUpper;
                if (!CheckedAdd(sideRowCount, 1u, sideRowCount)) {
                    SetError(error, L"The subdivision side-row count overflows 64-bit arithmetic.");
                    return false;
                }
            }

            if (sideCount == 4u) {
                if (!CheckedAdd(patchConstraintRowCount, 2u,
                                patchConstraintRowCount)) {
                    SetError(error, L"The subdivision constraint-row count overflows 64-bit arithmetic.");
                    return false;
                }
            } else {
                bounds.sectorOffset = sectorCount;
                if (sideCount > std::numeric_limits<std::size_t>::max() - sectorCount) {
                    SetError(error, L"The subdivision sector count overflows the addressable range.");
                    return false;
                }
                sectorCount += sideCount;
                if (!CheckedAdd(patchConstraintRowCount,
                                static_cast<std::uint64_t>(sideCount),
                                patchConstraintRowCount)) {
                    SetError(error, L"The subdivision constraint-row count overflows 64-bit arithmetic.");
                    return false;
                }
            }
        }
        if (std::find(referencedArcs.begin(), referencedArcs.end(), 0u) !=
            referencedArcs.end()) {
            SetError(error, L"Every canonical arc must participate in at least one logical patch side.");
            return false;
        }

        std::uint64_t variableCount64 = 0u;
        if (!CheckedAdd(static_cast<std::uint64_t>(arcCount),
                        static_cast<std::uint64_t>(arcCount), variableCount64) ||
            !CheckedAdd(variableCount64, static_cast<std::uint64_t>(sectorCount),
                        variableCount64) ||
            variableCount64 > options.maxVariables ||
            variableCount64 > static_cast<std::uint64_t>(
                std::numeric_limits<HighsInt>::max()) ||
            variableCount64 > std::numeric_limits<std::size_t>::max()) {
            SetError(error, L"The subdivision MILP exceeds maxVariables or HiGHS index limits.");
            return false;
        }
        const std::size_t variableCount = static_cast<std::size_t>(variableCount64);

        std::uint64_t rowCount64 = 0u;
        if (!CheckedAdd(static_cast<std::uint64_t>(arcCount),
                        static_cast<std::uint64_t>(arcCount), rowCount64) ||
            !CheckedAdd(rowCount64, sideRowCount, rowCount64) ||
            !CheckedAdd(rowCount64, patchConstraintRowCount, rowCount64) ||
            rowCount64 > static_cast<std::uint64_t>(
                std::numeric_limits<HighsInt>::max()) ||
            rowCount64 > std::numeric_limits<std::size_t>::max()) {
            SetError(error, L"The subdivision MILP exceeds HiGHS row index limits.");
            return false;
        }

        std::vector<LinearRow> rows;
        rows.reserve(static_cast<std::size_t>(rowCount64));
        const double negativeInfinity = -kHighsInf;

        for (std::size_t i = 0; i < arcCount; ++i) {
            if ((i & 0xffu) == 0u && IsCancelled(cancelled)) {
                SetError(error, L"Subdivision solving was cancelled during model construction.");
                return false;
            }
            const HighsInt arcColumn = static_cast<HighsInt>(i);
            const HighsInt deviationColumn = static_cast<HighsInt>(arcCount + i);

            LinearRow positiveDeviation = MakeRow(negativeInfinity, modelTargets[i]);
            AddCoefficient(positiveDeviation, arcColumn, 1.0);
            AddCoefficient(positiveDeviation, deviationColumn, -1.0);
            AppendRow(rows, std::move(positiveDeviation));

            LinearRow negativeDeviation = MakeRow(negativeInfinity, -modelTargets[i]);
            AddCoefficient(negativeDeviation, arcColumn, -1.0);
            AddCoefficient(negativeDeviation, deviationColumn, -1.0);
            AppendRow(rows, std::move(negativeDeviation));
        }

        for (std::size_t p = 0; p < problem.patches.size(); ++p) {
            if (IsCancelled(cancelled)) {
                SetError(error, L"Subdivision solving was cancelled during model construction.");
                return false;
            }
            const PatchSides& patch = problem.patches[p];
            const std::size_t sideCount = patch.sides.size();
            const PatchBounds& bounds = patchBounds[p];

            // All template side counts are uint32_t. Keep every logical side
            // representable even when it is a sum of canonical T-junction subarcs.
            for (std::size_t s = 0; s < sideCount; ++s) {
                LinearRow sideLimit = MakeRow(negativeInfinity,
                                              static_cast<double>(UINT32_MAX));
                AddSideCoefficients(sideLimit, patch.sides[s], 1.0);
                AppendRow(rows, std::move(sideLimit));
            }

            if (sideCount == 4u) {
                for (std::size_t pair = 0; pair < 2u; ++pair) {
                    LinearRow oppositeEquality = MakeRow(0.0, 0.0);
                    AddSideCoefficients(oppositeEquality, patch.sides[pair], 1.0);
                    AddSideCoefficients(oppositeEquality, patch.sides[pair + 2u], -1.0);
                    AppendRow(rows, std::move(oppositeEquality));
                }
                continue;
            }

            const std::size_t sectorOffset = bounds.sectorOffset;
            for (std::size_t i = 0; i < sideCount; ++i) {
                LinearRow fanEquation = MakeRow(0.0, 0.0);
                AddSideCoefficients(fanEquation, patch.sides[i], 1.0);
                const std::size_t oppositeSector = (i + 2u) % sideCount;
                AddCoefficient(fanEquation,
                    static_cast<HighsInt>(2u * arcCount + sectorOffset + i), -1.0);
                AddCoefficient(fanEquation,
                    static_cast<HighsInt>(2u * arcCount + sectorOffset + oppositeSector), -1.0);
                AppendRow(rows, std::move(fanEquation));
            }
        }

        if (rows.size() != static_cast<std::size_t>(rowCount64)) {
            SetError(error, L"The subdivision MILP row accounting is inconsistent.");
            return false;
        }

        std::uint64_t nonzeroCount64 = 0u;
        for (const LinearRow& row : rows) {
            if (!CheckedAdd(nonzeroCount64,
                            static_cast<std::uint64_t>(row.coefficients.size()),
                            nonzeroCount64)) {
                SetError(error, L"The subdivision MILP nonzero count overflows 64-bit arithmetic.");
                return false;
            }
        }
        if (nonzeroCount64 > options.maxNonzeros ||
            nonzeroCount64 > static_cast<std::uint64_t>(
                std::numeric_limits<HighsInt>::max()) ||
            nonzeroCount64 > std::numeric_limits<std::size_t>::max()) {
            SetError(error, L"The subdivision MILP exceeds HiGHS matrix index limits.");
            return false;
        }

        std::vector<HighsInt> rowStarts(rows.size());
        std::vector<HighsInt> columnIndices;
        std::vector<double> coefficients;
        std::vector<double> rowLower(rows.size());
        std::vector<double> rowUpper(rows.size());
        columnIndices.reserve(static_cast<std::size_t>(nonzeroCount64));
        coefficients.reserve(static_cast<std::size_t>(nonzeroCount64));
        for (std::size_t r = 0; r < rows.size(); ++r) {
            if ((r & 0xffu) == 0u && IsCancelled(cancelled)) {
                SetError(error, L"Subdivision solving was cancelled during matrix assembly.");
                return false;
            }
            rowStarts[r] = static_cast<HighsInt>(columnIndices.size());
            rowLower[r] = rows[r].lower;
            rowUpper[r] = rows[r].upper;
            for (const auto& entry : rows[r].coefficients) {
                columnIndices.push_back(entry.first);
                coefficients.push_back(entry.second);
            }
        }

        std::vector<double> columnCost(variableCount, 0.0);
        std::vector<double> columnLower(variableCount, 0.0);
        std::vector<double> columnUpper(variableCount, kHighsInf);
        for (std::size_t i = 0; i < arcCount; ++i) {
            columnLower[i] = static_cast<double>(arcLower[i]);
            columnUpper[i] = static_cast<double>(arcUpper[i]);
            const double normalizedWeight = problem.arcs[i].weight / maxWeight;
            if (!std::isfinite(normalizedWeight) || normalizedWeight <= 0.0) {
                SetError(error, L"Arc weight normalization is outside the solver numeric range.");
                return false;
            }
            columnCost[arcCount + i] = normalizedWeight;
        }

        std::vector<std::vector<std::uint64_t>> sectorUpper(problem.patches.size());
        for (std::size_t p = 0; p < problem.patches.size(); ++p) {
            const std::size_t sideCount = problem.patches[p].sides.size();
            if (sideCount == 4u) {
                continue;
            }
            const PatchBounds& bounds = patchBounds[p];
            sectorUpper[p].resize(sideCount, 0u);
            for (std::size_t i = 0; i < sideCount; ++i) {
                const std::size_t previousByTwo = (i + sideCount - 2u) % sideCount;
                sectorUpper[p][i] = std::min<std::uint64_t>(
                    std::min(bounds.sideUpper[i], bounds.sideUpper[previousByTwo]),
                    UINT32_MAX);
                if (sectorUpper[p][i] < 1u) {
                    SetError(error, L"A fan sector has no positive representable upper bound.");
                    return false;
                }
                const std::size_t column = 2u * arcCount +
                    patchBounds[p].sectorOffset + i;
                columnLower[column] = 1.0;
                columnUpper[column] = static_cast<double>(sectorUpper[p][i]);
            }
        }

        if (IsCancelled(cancelled)) {
            SetError(error, L"Subdivision solving was cancelled before HiGHS execution.");
            return false;
        }

        Highs highs;
        if (!HiGHSOk(highs.setOptionValue("threads", 1)) ||
            !HiGHSOk(highs.setOptionValue("output_flag", false)) ||
            !HiGHSOk(highs.setOptionValue("log_to_console", false)) ||
            !HiGHSOk(highs.setOptionValue("presolve", "on")) ||
            !HiGHSOk(highs.setOptionValue("time_limit", options.timeLimitSeconds)) ||
            !HiGHSOk(highs.setOptionValue("mip_rel_gap", 0.0)) ||
            !HiGHSOk(highs.setOptionValue("mip_abs_gap", 0.0)) ||
            !HiGHSOk(highs.setOptionValue("mip_max_nodes",
                                          static_cast<HighsInt>(options.maxNodes))) ||
            !HiGHSOk(highs.changeObjectiveSense(ObjSense::kMinimize))) {
            SetError(error, L"HiGHS rejected a subdivision solver option.");
            return false;
        }

        const HighsInt highsVariableCount = static_cast<HighsInt>(variableCount);
        const HighsInt highsRowCount = static_cast<HighsInt>(rows.size());
        const HighsInt highsNonzeroCount = static_cast<HighsInt>(nonzeroCount64);
        const HighsStatus addColumns = highs.addCols(
            highsVariableCount, columnCost.data(), columnLower.data(),
            columnUpper.data(), 0, nullptr, nullptr, nullptr);
        if (!HiGHSOk(addColumns)) {
            SetError(error, L"HiGHS failed to add subdivision variables.");
            return false;
        }

        // The range overload consumes one type per column, not a scalar.
        const std::vector<HighsVarType> arcTypes(arcCount, HighsVarType::kInteger);
        if (!HiGHSOk(highs.changeColsIntegrality(
                0, static_cast<HighsInt>(arcCount - 1u), arcTypes.data()))) {
            SetError(error, L"HiGHS failed to mark canonical arc counts integer.");
            return false;
        }
        const std::vector<HighsVarType> sectorTypes(sectorCount, HighsVarType::kInteger);
        if (sectorCount != 0u &&
            !HiGHSOk(highs.changeColsIntegrality(
                static_cast<HighsInt>(2u * arcCount), highsVariableCount - 1,
                sectorTypes.data()))) {
            SetError(error, L"HiGHS failed to mark fan sectors integer.");
            return false;
        }

        const HighsStatus addRows = highs.addRows(
            highsRowCount, rowLower.data(), rowUpper.data(), highsNonzeroCount,
            rowStarts.data(), columnIndices.data(), coefficients.data());
        if (!HiGHSOk(addRows)) {
            SetError(error, L"HiGHS failed to add subdivision constraints.");
            return false;
        }

        CancelContext cancelContext{&cancelled};
        if (cancelled) {
            if (!HiGHSOk(highs.setCallback(InterruptIfCancelled, &cancelContext)) ||
                !HiGHSOk(highs.startCallback(kCallbackSimplexInterrupt)) ||
                !HiGHSOk(highs.startCallback(kCallbackMipInterrupt))) {
                SetError(error, L"HiGHS failed to install solver cancellation callbacks.");
                return false;
            }
        }

        const HighsStatus runStatus = highs.run();
        if (IsCancelled(cancelled)) {
            SetError(error, L"Subdivision solving was cancelled.");
            return false;
        }
        const HighsModelStatus modelStatus = highs.getModelStatus();
        if (runStatus == HighsStatus::kError ||
            modelStatus != HighsModelStatus::kOptimal) {
            if (modelStatus == HighsModelStatus::kInfeasible) {
                SetError(error, L"The shared-arc subdivision MILP is infeasible.");
            } else if (modelStatus == HighsModelStatus::kTimeLimit ||
                       modelStatus == HighsModelStatus::kIterationLimit ||
                       modelStatus == HighsModelStatus::kSolutionLimit ||
                       modelStatus == HighsModelStatus::kObjectiveBound ||
                       modelStatus == HighsModelStatus::kInterrupt ||
                       modelStatus == HighsModelStatus::kHighsInterrupt) {
                SetError(error, L"HiGHS stopped before proving an optimal subdivision; the budget or interrupt was reached.");
            } else {
                SetError(error, L"HiGHS did not prove an optimal subdivision.");
            }
            return false;
        }

        const HighsSolution& solution = highs.getSolution();
        if (!solution.value_valid || solution.col_value.size() != variableCount) {
            SetError(error, L"HiGHS reported optimality without a complete primal solution.");
            return false;
        }

        SubdivisionResult candidate;
        candidate.arcSegments.resize(arcCount);
        candidate.patchSectors.resize(problem.patches.size());
        for (std::size_t i = 0; i < arcCount; ++i) {
            std::uint32_t rounded = 0u;
            if (!RoundToUInt32(solution.col_value[i], rounded) ||
                rounded < arcLower[i] || rounded > arcUpper[i]) {
                SetError(error, L"HiGHS returned a fractional or out-of-bounds canonical arc count.");
                return false;
            }
            candidate.arcSegments[i] = rounded;
        }

        for (std::size_t p = 0; p < problem.patches.size(); ++p) {
            const std::size_t sideCount = problem.patches[p].sides.size();
            if (sideCount == 4u) {
                continue;
            }
            auto& patchSectors = candidate.patchSectors[p];
            patchSectors.resize(sideCount);
            for (std::size_t i = 0; i < sideCount; ++i) {
                const std::size_t sectorIndex = patchBounds[p].sectorOffset + i;
                const std::size_t column = 2u * arcCount + sectorIndex;
                std::uint32_t rounded = 0u;
                if (!RoundToUInt32(solution.col_value[column], rounded) || rounded == 0u ||
                    rounded > sectorUpper[p][i]) {
                    SetError(error, L"HiGHS returned a fractional or invalid positive fan sector.");
                    return false;
                }
                patchSectors[i] = rounded;
            }
        }

        double modelObjective = 0.0;
        double trueObjective = 0.0;
        for (std::size_t i = 0; i < arcCount; ++i) {
            const double normalizedWeight = problem.arcs[i].weight / maxWeight;
            const double count = static_cast<double>(candidate.arcSegments[i]);
            modelObjective += normalizedWeight * std::abs(count - modelTargets[i]);
            trueObjective += problem.arcs[i].weight *
                             std::abs(count - targetSegments[i]);
        }
        if (!std::isfinite(modelObjective) || !std::isfinite(trueObjective)) {
            SetError(error, L"The independently reconstructed subdivision objective is non-finite.");
            return false;
        }
        const double solverObjective = highs.getObjectiveValue();
        const double objectiveTolerance = 1.0e-7 *
            std::max(1.0, std::max(std::abs(modelObjective), std::abs(solverObjective)));
        if (!std::isfinite(solverObjective) ||
            std::abs(solverObjective - modelObjective) > objectiveTolerance) {
            SetError(error, L"The HiGHS objective does not match the independently reconstructed arc objective.");
            return false;
        }

        // Independently recheck every logical side, opposite-edge pair, and
        // fan equation before publishing any result.
        for (std::size_t p = 0; p < problem.patches.size(); ++p) {
            const PatchSides& patch = problem.patches[p];
            const std::size_t sideCount = patch.sides.size();
            std::vector<std::uint64_t> sideSegments(sideCount, 0u);
            for (std::size_t s = 0; s < sideCount; ++s) {
                for (const OrientedArc& use : patch.sides[s]) {
                    std::uint64_t sum = 0u;
                    if (!CheckedAdd(sideSegments[s], candidate.arcSegments[use.arc], sum)) {
                        SetError(error, L"Independent side-count verification overflowed.");
                        return false;
                    }
                    sideSegments[s] = sum;
                }
                if (sideSegments[s] == 0u || sideSegments[s] > UINT32_MAX) {
                    SetError(error, L"An independently reconstructed logical side count is invalid.");
                    return false;
                }
            }
            if (sideCount == 4u) {
                if (sideSegments[0] != sideSegments[2] ||
                    sideSegments[1] != sideSegments[3]) {
                    SetError(error, L"Independent regular-quad opposite-side validation failed.");
                    return false;
                }
            } else {
                const auto& patchSectors = candidate.patchSectors[p];
                for (std::size_t i = 0; i < sideCount; ++i) {
                    const std::uint64_t expected =
                        static_cast<std::uint64_t>(patchSectors[i]) +
                        patchSectors[(i + 2u) % sideCount];
                    if (patchSectors[i] == 0u || expected != sideSegments[i]) {
                        SetError(error, L"Independent positive fan-sector and side-count validation failed.");
                        return false;
                    }
                }
            }
        }

        candidate.objective = trueObjective;
        output = std::move(candidate);
        error.clear();
        return true;
    } catch (const std::bad_alloc&) {
        SetError(error, L"Subdivision MILP allocation failed.");
        return false;
    } catch (const std::length_error&) {
        SetError(error, L"Subdivision MILP allocation exceeds the container limit.");
        return false;
    }
}

} // namespace qiewer::preview::optimize::detail::quadwild
