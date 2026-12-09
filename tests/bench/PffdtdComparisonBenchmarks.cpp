// The receiver signals of the project's FDTD solver for the comparison with
// PFFDTD, an external FDTD implementation (B. Hamilton,
// https://github.com/bsxfun/pffdtd, MIT; LF-Step 8, owner's decision 4 in
// docs/development-plan.md 6.13). scripts/compare-pffdtd.py reads what this
// writes, runs PFFDTD on the same two cases and prints the comparison. It
// reports; it checks nothing about the result. Not run by ctest or by CI. Run
// by hand in a release build, with nothing else heavy on the machine:
//   SPATIAL_PFFDTD_OUT=<folder> spatial_core_bench "[report][pffdtd]"
// Without SPATIAL_PFFDTD_OUT the files go to
// <temporary folder>/spatial-pffdtd-comparison; the folder is printed.
//
// The cases: a closed box 5 x 4 x 3 m, c = 343 m/s, cut into 50 x 40 x 30
// cubic cells of 0.1 m (the walls on the cell faces, the pressure at the
// cell centres, as PFFDTD's Cartesian grid places them for this box).
//   A: six rigid walls.
//   B: six walls of the same real specific impedance xi = 9 (the
//      frequency-independent admittance gamma = 1/9; normal-incidence
//      reflection coefficient (xi - 1) / (xi + 1) = 0.8).
// Each case is run twice:
//   "production": the grid of FdtdGrid::create (8 points per wavelength at
//                 428.75 Hz gives h = 0.1 m), Courant number 0.95 / sqrt(3);
//   "courant-0.999": the same cells with the time step of PFFDTD's Cartesian
//                 scheme, Courant number 0.999 / sqrt(3)
//                 (pffdtd/python/fdtd/sim_consts.py), so that the two codes
//                 run the same discrete system apart from the walls.
// The source and the receivers sit on cell centres (all eight trilinear
// weights but one are 0). The source signal is a unit sample, s^0 = 1 Pa m
// and s^n = 0 after it (PFFDTD's "impulse" input), so each file holds the
// discrete impulse response; the two codes' outputs are then processed the
// same way by the script. Step n adds (4 pi c^2 dt^2 / V) w_j s^n to p^{n+1}
// (pointSourceGain); PFFDTD adds c^2 dt^2 / V, so ours is 4 pi times
// PFFDTD's. The signals are p^n at n dt for n = 0 .. samples - 1, with
// p^0 = 0, as runFdtd records them (PFFDTD records u^n before adding the
// input of step n: the same convention). The solver is FdtdParallelSolver on
// 4 threads (the solver of simulateWaveField; its fields equal FdtdSolver's
// bit for bit).
//
// Files, in the output folder:
//   ours-meta.json  the grid, positions, walls and runs (format below);
//   <run>.f64       per run, the receivers' signals as float64 in the
//                   machine's byte order (little-endian; checked at compile
//                   time), receiver after receiver: receivers x samples.
// ours-meta.json: {"format": "spatial-pffdtd-comparison 1",
//   "speedOfSoundMetresPerSecond", "roomM": [W, D, H], "cellCounts",
//   "spacingM", "source": {"cell", "positionM", "largestWeight"},
//   "receivers": [{"cell", "positionM", "largestWeight"}, ...],
//   "runs": [{"name", "case", "specificImpedance" (null when rigid),
//             "courantNumber", "timeStepSeconds", "sampleRateHz",
//             "durationSeconds", "samples" (ceil(duration / dt)),
//             "sourceGainPa", "solverThreads", "solverSeconds", "file",
//             "modes": [{"order", "continuousHz", "discreteHz"}, ...]}]}.
// "modes" (rigid runs only) are spatial::rigidRoomModes of the run's grid up
// to 160 Hz. "largestWeight" is the largest of the eight trilinear weights of
// the point (1 on a cell centre, apart from rounding: (i + 1/2) h is not
// exact in binary, and 0.99999999999998934 was measured).

#include <spatial/AcousticExcitation.h>
#include <spatial/AcousticImpedanceModel.h>
#include <spatial/AcousticReceiver.h>
#include <spatial/FdtdBoundaryCondition.h>
#include <spatial/FdtdGrid.h>
#include <spatial/FdtdParallelSolver.h>
#include <spatial/ModalAnalyzer.h>
#include <spatial/RoomModel.h>
#include <spatial/Vec3.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
static_assert (std::endian::native == std::endian::little, "the .f64 files are written little-endian");

using Clock = std::chrono::steady_clock;
using CellIndex = std::array<std::size_t, spatial::fdtdAxisCount>;

constexpr double soundSpeed = 343.0;
constexpr spatial::RoomDimensions room { 5.0, 4.0, 3.0 };
constexpr double spacingM = 0.1;
constexpr CellIndex cellCounts { 50, 40, 30 };
// PFFDTD's Courant number for the Cartesian scheme is 0.999 * sqrt(1/3)
// ("back off to remove nyquist mode", python/fdtd/sim_consts.py).
constexpr double pffdtdCourantFactor = 0.999;
// The specific impedance of the six walls of case B.
constexpr double specificImpedance = 9.0;
constexpr double rigidSeconds = 4.0;
constexpr double absorbingSeconds = 2.0;
constexpr std::size_t solverThreads = 4;
constexpr double modeListMaxHz = 160.0;

// Cell (i, j, k) has its centre at ((i + 1/2) h, (j + 1/2) h, (k + 1/2) h).
// Chosen away from the walls (at least 3.5 cells, 0.35 m) and from the nodal planes
// of the modes up to about 150 Hz (|cos(m pi x / L)| >= 0.1 for m_x <= 4,
// m_y <= 3, m_z <= 2 at the source and receiver 1).
constexpr CellIndex sourceCell { 5, 4, 3 };                                  // (0.55, 0.45, 0.35) m
constexpr std::array<CellIndex, 3> receiverCells { CellIndex { 45, 35, 26 }, // (4.55, 3.55, 2.65) m
                                                   CellIndex { 33, 13, 19 }, // (3.35, 1.35, 1.95) m
                                                   CellIndex { 16, 26, 10 } }; // (1.65, 2.65, 1.05) m

struct RunSpec
{
    std::string name;
    char caseName = 'A';
    bool absorbing = false;
    bool production = true;
    double seconds = 0.0;
};

struct RunOutput
{
    std::vector<std::vector<double>> signals;
    double solverSeconds = 0.0;
};

std::filesystem::path outputFolder()
{
#if defined(_MSC_VER)
    // C4996 suggests _dupenv_s; the value is only read here, once.
    #pragma warning(push)
    #pragma warning(disable : 4996)
#endif
    const char* text = std::getenv ("SPATIAL_PFFDTD_OUT");
#if defined(_MSC_VER)
    #pragma warning(pop)
#endif
    if (text != nullptr && *text != '\0')
        return std::filesystem::path (text);
    return std::filesystem::temp_directory_path() / "spatial-pffdtd-comparison";
}

spatial::FdtdGrid makeGrid (bool production)
{
    std::optional<spatial::FdtdGrid> grid;
    if (production)
    {
        // h = c / (f_max N_lambda) = 343 / (428.75 * 8) = 0.1 m, then
        // N_a = L_a / h and the time step of create() (Courant 0.95 / sqrt(3)).
        spatial::FdtdGridSettings settings;
        settings.pointsPerWavelength = spatial::FdtdGridSettings::defaultPointsPerWavelength;
        settings.maximumFrequencyHz = soundSpeed / (spacingM * settings.pointsPerWavelength);
        grid = spatial::FdtdGrid::create (room, soundSpeed, settings);
    }
    else
    {
        const auto timeStep = pffdtdCourantFactor * std::sqrt (1.0 / 3.0) * spacingM / soundSpeed;
        grid = spatial::FdtdGrid::withTimeStep (room, cellCounts, soundSpeed, timeStep);
    }
    REQUIRE (grid.has_value());
    REQUIRE (grid->cellCounts() == cellCounts);
    for (std::size_t axis = 0; axis < spatial::fdtdAxisCount; ++axis)
        REQUIRE (std::abs (grid->spacingM (axis) - spacingM) < 1e-15);
    return *grid;
}

spatial::FdtdWalls makeWalls (bool absorbing)
{
    spatial::FdtdWalls walls {};
    if (absorbing)
        for (auto& wall : walls)
            wall.conductance = 1.0 / specificImpedance;
    return walls;
}

spatial::Vec3 centreOf (const spatial::FdtdGrid& grid, const CellIndex& cell)
{
    return grid.cellCentreM (cell[0], cell[1], cell[2]);
}

double largestWeight (const spatial::FdtdPointWeights& weights)
{
    double largest = 0.0;
    for (const auto& entry : weights)
        largest = std::max (largest, entry.weight);
    return largest;
}

std::size_t sampleCount (const spatial::FdtdGrid& grid, double seconds)
{
    // ceil(duration / dt), as PFFDTD's SimComms.prepare_source_signals.
    return static_cast<std::size_t> (std::ceil (seconds / grid.timeStepSeconds()));
}

// p^n at each receiver for n = 0 .. samples - 1 with a unit-sample source,
// recorded as runFdtd records it.
RunOutput runImpulse (const spatial::FdtdGrid& grid, const spatial::FdtdWalls& walls, std::size_t samples)
{
    spatial::FdtdParallelSolver solver (grid, walls, solverThreads);
    const spatial::AcousticExcitation source (grid, centreOf (grid, sourceCell), std::vector<double> { 1.0 });
    std::vector<spatial::AcousticReceiver> receivers;
    for (const auto& cell : receiverCells)
        receivers.emplace_back (grid, centreOf (grid, cell));

    RunOutput output;
    output.signals.resize (receivers.size());
    for (auto& signal : output.signals)
        signal.assign (samples, 0.0);
    const auto start = Clock::now();
    for (std::size_t n = 0; n < samples; ++n)
    {
        // p^n comes from the step that adds s^{n-1}.
        if (n > 0)
            solver.advance (source.weights(), source.gain() * source.value (n - 1));
        for (std::size_t r = 0; r < receivers.size(); ++r)
            output.signals[r][n] = receivers[r].read (solver.current());
    }
    output.solverSeconds = std::chrono::duration<double> (Clock::now() - start).count();
    return output;
}

void writeSignals (const std::filesystem::path& file, const std::vector<std::vector<double>>& signals)
{
    std::ofstream stream (file, std::ios::binary | std::ios::trunc);
    REQUIRE (stream.good());
    for (const auto& signal : signals)
        stream.write (reinterpret_cast<const char*> (signal.data()),
                      static_cast<std::streamsize> (signal.size() * sizeof (double)));
    stream.close();
    REQUIRE (! stream.fail());
}

std::string jsonNumber (double value)
{
    REQUIRE (std::isfinite (value));
    std::ostringstream text;
    text << std::setprecision (17) << value;
    return text.str();
}

std::string jsonCell (const CellIndex& cell)
{
    return "[" + std::to_string (cell[0]) + ", " + std::to_string (cell[1]) + ", " + std::to_string (cell[2]) + "]";
}

std::string jsonPoint (const spatial::Vec3& point)
{
    return "[" + jsonNumber (point.x) + ", " + jsonNumber (point.y) + ", " + jsonNumber (point.z) + "]";
}

std::string jsonPosition (const spatial::FdtdGrid& grid, const CellIndex& cell)
{
    const auto position = centreOf (grid, cell);
    return "{\"cell\": " + jsonCell (cell) + ", \"positionM\": " + jsonPoint (position)
           + ", \"largestWeight\": " + jsonNumber (largestWeight (grid.pointWeights (position))) + "}";
}

std::string jsonModes (const spatial::FdtdGrid& grid)
{
    std::string text = "[";
    bool first = true;
    for (const auto& mode : spatial::rigidRoomModes (grid, modeListMaxHz))
    {
        text += first ? "\n      " : ",\n      ";
        first = false;
        text += "{\"order\": " + jsonCell (mode.order) + ", \"continuousHz\": " + jsonNumber (mode.continuousFrequencyHz)
                + ", \"discreteHz\": " + jsonNumber (mode.discreteFrequencyHz) + "}";
    }
    return text + "]";
}

} // namespace

TEST_CASE ("PFFDTD comparison receiver signals report", "[report][pffdtd]")
{
    const auto folder = outputFolder();
    std::filesystem::create_directories (folder);
    std::cout << "PFFDTD comparison: writing to " << folder.string() << "\n";

    const std::vector<RunSpec> specs {
        { "A-production", 'A', false, true, rigidSeconds },
        { "A-courant-0.999", 'A', false, false, rigidSeconds },
        { "B-production", 'B', true, true, absorbingSeconds },
        { "B-courant-0.999", 'B', true, false, absorbingSeconds },
    };

    const auto referenceGrid = makeGrid (true);
    std::ostringstream meta;
    meta << "{\n  \"format\": \"spatial-pffdtd-comparison 1\",\n";
    meta << "  \"speedOfSoundMetresPerSecond\": " << jsonNumber (soundSpeed) << ",\n";
    meta << "  \"roomM\": [" << jsonNumber (room.widthM) << ", " << jsonNumber (room.depthM) << ", " << jsonNumber (room.heightM)
         << "],\n";
    meta << "  \"cellCounts\": " << jsonCell (cellCounts) << ",\n";
    meta << "  \"spacingM\": [" << jsonNumber (referenceGrid.spacingM (0)) << ", " << jsonNumber (referenceGrid.spacingM (1)) << ", "
         << jsonNumber (referenceGrid.spacingM (2)) << "],\n";
    meta << "  \"source\": " << jsonPosition (referenceGrid, sourceCell) << ",\n";
    meta << "  \"receivers\": [";
    for (std::size_t r = 0; r < receiverCells.size(); ++r)
        meta << (r == 0 ? "\n    " : ",\n    ") << jsonPosition (referenceGrid, receiverCells[r]);
    meta << "],\n  \"runs\": [";

    std::cout << std::left << std::setw (18) << "run" << std::setw (10) << "Courant" << std::setw (12) << "fs (Hz)" << std::setw (10)
              << "samples" << "solver time\n";
    for (std::size_t index = 0; index < specs.size(); ++index)
    {
        const auto& spec = specs[index];
        const auto grid = makeGrid (spec.production);
        const auto walls = makeWalls (spec.absorbing);
        const auto samples = sampleCount (grid, spec.seconds);
        const auto output = runImpulse (grid, walls, samples);
        const auto file = spec.name + ".f64";
        writeSignals (folder / file, output.signals);

        const auto courant = soundSpeed * grid.timeStepSeconds() / grid.spacingM (0);
        std::cout << std::left << std::setw (18) << spec.name << std::setw (10) << std::setprecision (6) << courant << std::setw (12)
                  << std::setprecision (8) << grid.sampleRateHz() << std::setw (10) << samples << std::setprecision (3)
                  << output.solverSeconds << " s\n";

        meta << (index == 0 ? "\n    " : ",\n    ") << "{\"name\": \"" << spec.name << "\", \"case\": \"" << spec.caseName << "\", ";
        meta << "\"specificImpedance\": " << (spec.absorbing ? jsonNumber (specificImpedance) : std::string ("null")) << ", ";
        meta << "\"courantNumber\": " << jsonNumber (courant) << ", \"timeStepSeconds\": " << jsonNumber (grid.timeStepSeconds())
             << ", \"sampleRateHz\": " << jsonNumber (grid.sampleRateHz()) << ", \"durationSeconds\": " << jsonNumber (spec.seconds)
             << ", \"samples\": " << samples
             << ", \"sourceGainPa\": " << jsonNumber (spatial::pointSourceGain (grid)) << ", \"solverThreads\": " << solverThreads
             << ", \"solverSeconds\": " << jsonNumber (output.solverSeconds) << ", \"file\": \"" << file << "\"";
        if (! spec.absorbing)
            meta << ",\n     \"modes\": " << jsonModes (grid);
        meta << "}";
    }
    meta << "]\n}\n";

    std::ofstream metaFile (folder / "ours-meta.json", std::ios::trunc);
    REQUIRE (metaFile.good());
    metaFile << meta.str();
    metaFile.close();
    REQUIRE (! metaFile.fail());
    std::cout << "Wrote " << (folder / "ours-meta.json").string() << "\n";
}
