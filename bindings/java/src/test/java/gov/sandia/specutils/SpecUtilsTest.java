package gov.sandia.specutils;

// Explicit imports (redundant in-package, but required if this file is
// stripped of its `package` line and compiled in the default package,
// which is what the CI step does to mirror the SWIG binding's layout).
import gov.sandia.specutils.SpecFile;
import gov.sandia.specutils.Measurement;
import gov.sandia.specutils.EnergyCalibration;
import gov.sandia.specutils.EnergyCalType;
import gov.sandia.specutils.SaveSpectrumAsType;
import gov.sandia.specutils.SpecUtilsException;
import gov.sandia.specutils.DetectorType;
import gov.sandia.specutils.ParserType;
import gov.sandia.specutils.SourceType;
import gov.sandia.specutils.internal.HandleCleaner;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.lang.ref.WeakReference;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * Smoke test for the hand-written JNI bindings. Mirrors
 * {@code bindings/swig/java_test/TestSpecUtils.java} but uses the new API
 * (try-with-resources, exceptions instead of bool returns, camelCase
 * method names, primitive float[] instead of FloatVector).
 *
 * Usage (from build dir):
 *   javac -classpath .:SpecUtils.jar SpecUtilsTest.java
 *   java -Djava.library.path="." -classpath .:SpecUtils.jar SpecUtilsTest [spectrum-file]
 */
public class SpecUtilsTest {

    static int testsPassed = 0;
    static int testsFailed = 0;

    static void check(String name, boolean condition) {
        if (condition) {
            testsPassed++;
            System.out.println("  PASS: " + name);
        } else {
            testsFailed++;
            System.out.println("  FAIL: " + name);
        }
    }

    public static void main(String[] args) {
        System.out.println("=== SpecUtils JNI Bindings Test ===\n");

        String testFile = findTestFile(args);

        try (SpecFile specFile = new SpecFile()) {
            check("SpecFile created", specFile != null);
            check("No measurements initially", specFile.numberMeasurements() == 0);

            if (testFile == null) {
                System.out.println("\nSkipping file I/O tests (no test file found)");
            } else {
                System.out.println("\nTest: Load spectrum file (" + testFile + ")");
                try {
                    specFile.loadFile(testFile);
                    check("File loaded successfully", true);
                } catch (SpecUtilsException e) {
                    check("File loaded successfully", false);
                    System.err.println("    " + e.getMessage());
                    System.exit(1);
                }

                int numMeas = specFile.numberMeasurements();
                check("Has measurements", numMeas > 0);
                System.out.println("    Number of measurements: " + numMeas);
                System.out.println("    Manufacturer: " + specFile.manufacturer());
                System.out.println("    Model: " + specFile.instrumentModel());

                if (numMeas > 0) {
                    System.out.println("\nTest: Access measurement data");
                    Measurement meas = specFile.measurement(0);
                    check("Got measurement", meas != null);
                    if (meas != null) {
                        float realTime = meas.realTime();
                        float liveTime = meas.liveTime();
                        check("Real time > 0", realTime > 0);
                        check("Live time > 0", liveTime > 0);
                        System.out.println("    Real time: " + realTime + "s");
                        System.out.println("    Live time: " + liveTime + "s");

                        float[] counts = meas.gammaChannelCounts();
                        check("Has gamma counts", counts.length > 0);
                        System.out.println("    Number of channels: " + counts.length);

                        double totalCounts = 0;
                        for (float c : counts) totalCounts += c;
                        check("Total counts > 0", totalCounts > 0);
                        System.out.println("    Total counts: " + totalCounts);

                        System.out.println("\nTest: Energy calibration");
                        EnergyCalibration cal = meas.energyCalibration();
                        check("Has energy calibration", cal != null);
                        if (cal != null) {
                            EnergyCalType t = cal.type();
                            check("Cal type not invalid",
                                t != EnergyCalType.InvalidEquationType);
                            System.out.println("    Cal type: " + t);
                            // the returned cal holds its own reference; release it
                            cal.close();
                        }
                    }
                }

                System.out.println("\nTest: Write spectrum file (PCF round-trip)");
                java.io.File outFile = new java.io.File("test_output.pcf");
                try {
                    specFile.writeToFile(outFile.getPath(), SaveSpectrumAsType.Pcf);
                    check("Wrote PCF file", outFile.exists() && outFile.length() > 0);

                    try (SpecFile reloaded = new SpecFile()) {
                        reloaded.loadFile(outFile.getPath());
                        check("Reloaded PCF has measurements",
                            reloaded.numberMeasurements() > 0);
                    }
                } catch (SpecUtilsException e) {
                    check("Wrote PCF file", false);
                    System.err.println("    " + e.getMessage());
                } finally {
                    if (outFile.exists()) outFile.delete();
                }
            }
        }

        // Reference-counted measurements must remain valid after their parent SpecFile is closed.
        if (testFile != null) {
            System.out.println("\nTest: measurement outlives its SpecFile (reference counted)");
            Measurement held = null;
            double gammaSumBefore = 0.0;
            String detNameBefore = null;

            SpecFile sf = new SpecFile();
            sf.loadFile(testFile);
            if (sf.numberMeasurements() > 0) {
                held = sf.measurement(0);
                check("Got measurement to hold", held != null);
            }
            if (held != null) {
                gammaSumBefore = held.gammaCountSum();
                detNameBefore = held.detectorName();
            }

            // Close the parent file while still holding the measurement.
            sf.close();

            if (held != null) {
                check("Measurement readable after SpecFile closed",
                      held.gammaCountSum() == gammaSumBefore
                      && detNameBefore.equals(held.detectorName())
                      && held.numberGammaChannels() > 0);
                held.close();
            }
        }

        // Exercise error handling: loadFile of missing path should throw
        System.out.println("\nTest: loadFile throws on missing path");
        boolean threw = false;
        try (SpecFile sf = new SpecFile()) {
            sf.loadFile("does/not/exist.n42");
        } catch (SpecUtilsException e) {
            threw = true;
        }
        check("loadFile threw on missing path", threw);

        runRegressionTests(testFile);

        System.out.println("\n=== Results ===");
        System.out.println("Passed: " + testsPassed);
        System.out.println("Failed: " + testsFailed);
        System.exit(testsFailed > 0 ? 1 : 0);
    }

    // =========================================================================
    //  Regression tests for ownership / lifetime / exception bugs.  Several of
    //  these crashed the JVM (double free, use after free, or a C++ exception
    //  escaping through JNI) before they were fixed, so a "pass" here mostly
    //  means "the JVM is still alive and the values are right".
    // =========================================================================

    interface TestBody {
        void run() throws Exception;
    }

    static void runTest(String name, TestBody body) {
        System.out.println("\nTest: " + name);
        try {
            body.run();
        } catch (Throwable t) {
            check(name + " (unexpected " + t.getClass().getSimpleName() + ": " + t.getMessage() + ")", false);
            t.printStackTrace(System.out);
        }
    }

    interface ThrowingRunnable {
        void run() throws Exception;
    }

    /** Checks that {@code body} throws an exception of class {@code expected}. */
    static void checkThrows(String name, Class<? extends Throwable> expected, ThrowingRunnable body) {
        try {
            body.run();
            check(name + " (no exception thrown)", false);
        } catch (Throwable t) {
            final boolean ok = expected.isInstance(t);
            check(name + (ok ? "" : " (threw " + t + ")"), ok);
        }
    }

    /**
     * Runs the garbage collector until {@code ref} is cleared, and the number
     * of registered native cleanups is back down to {@code target}.
     */
    static boolean collectGarbage(WeakReference<?> ref, int target) {
        for (int i = 0; i < 500; i++) {
            if (ref.get() == null && HandleCleaner.registeredCount() <= target) {
                return true;
            }
            System.gc();
            try {
                Thread.sleep(10);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return false;
            }
        }
        return false;
    }

    /** A new, not yet existing, temporary file path (writeToFile never overwrites). */
    static File tempPath(String suffix) throws IOException {
        File f = File.createTempFile("specutils_jni_test", suffix);
        if (!f.delete()) throw new IOException("could not delete " + f);
        f.deleteOnExit();
        return f;
    }

    static boolean contains(byte[] haystack, byte[] needle) {
        outer:
        for (int i = 0; i + needle.length <= haystack.length; i++) {
            for (int j = 0; j < needle.length; j++) {
                if (haystack[i + j] != needle[j]) continue outer;
            }
            return true;
        }
        return false;
    }

    static Measurement makeMeasurement(int nchannel, float a, float b, String detName, int sample) {
        Measurement m = new Measurement();
        float[] counts = new float[nchannel];
        for (int i = 0; i < nchannel; i++) counts[i] = i + 1;
        m.setGammaCounts(counts, 10.0f, 11.0f);
        try (EnergyCalibration cal = new EnergyCalibration()) {
            cal.setPolynomial(nchannel, new float[] {a, b}, null);
            cal.toCountedRef();
            m.setEnergyCalibration(cal);
        }
        m.setDetectorName(detName);
        m.setSampleNumber(sample);
        return m;
    }

    // Separate methods, so no reference to the object stays in the caller's stack frame.
    static WeakReference<SpecFile> makeGarbageClone(SpecFile f) {
        SpecFile clone = f.cloneFile();
        if (clone.numberMeasurements() != f.numberMeasurements()) {
            throw new IllegalStateException("clone has a different number of measurements");
        }
        return new WeakReference<>(clone);
    }

    static WeakReference<EnergyCalibration> setGarbageCountedRefCal(Measurement m, int nchannel) {
        EnergyCalibration cal = new EnergyCalibration();
        cal.setPolynomial(nchannel, new float[] {1.0f, 3.0f}, null);
        cal.toCountedRef();
        m.setEnergyCalibration(cal);
        return new WeakReference<>(cal);  // deliberately not closed
    }

    static void runRegressionTests(final String testFile) {

        runTest("cloneFile, then garbage collect the clone", () -> {
            try (SpecFile f = new SpecFile()) {
                if (testFile != null) f.loadFile(testFile);
                final int before = HandleCleaner.registeredCount();
                WeakReference<SpecFile> ref = makeGarbageClone(f);
                check("clone was collected and cleaned up", collectGarbage(ref, before));

                try (SpecFile clone = f.cloneFile()) {
                    f.close();
                    check("clone usable after original closed",
                          testFile == null || clone.numberMeasurements() > 0);
                }
            }
        });

        runTest("toCountedRef, then garbage collect the calibration wrapper", () -> {
            try (Measurement m = new Measurement()) {
                m.setGammaCounts(new float[16], 1.0f, 1.0f);
                final int before = HandleCleaner.registeredCount();
                WeakReference<EnergyCalibration> ref = setGarbageCountedRefCal(m, 16);
                check("calibration wrapper was collected and cleaned up", collectGarbage(ref, before));

                try (EnergyCalibration cal = m.energyCalibration()) {
                    float[] coefs = cal.coefficients();
                    check("measurement's calibration still intact after GC",
                          coefs.length == 2 && coefs[0] == 1.0f && coefs[1] == 3.0f
                          && cal.numberChannels() == 16 && cal.energyForChannel(2.0) == 7.0);
                }
            }

            EnergyCalibration cal = new EnergyCalibration();
            cal.setPolynomial(8, new float[] {0.0f, 2.0f}, null);
            cal.toCountedRef();
            cal.toCountedRef();  // second call is a no-op
            check("counted-ref calibration readable", cal.upperEnergy() == 16.0f);
            checkThrows("counted-ref calibration can not be modified", SpecUtilsException.class,
                        () -> cal.setPolynomial(8, new float[] {0.0f, 1.0f}, null));
            cal.close();
            cal.close();  // second close is a no-op
            checkThrows("closed calibration throws IllegalStateException", IllegalStateException.class,
                        () -> cal.type());
        });

        runTest("adding the same Measurement twice", () -> {
            try (SpecFile f1 = new SpecFile(); SpecFile f2 = new SpecFile()) {
                Measurement m = makeMeasurement(32, 0.0f, 3.0f, "Det1", 1);
                f1.addMeasurement(m, true);
                check("added to first file", f1.numberMeasurements() == 1);

                checkThrows("second add to the same file rejected", IllegalArgumentException.class,
                            () -> f1.addMeasurement(m, true));
                checkThrows("add to a second file rejected", IllegalArgumentException.class,
                            () -> f2.addMeasurement(m, true));
                check("files unchanged by rejected adds",
                      f1.numberMeasurements() == 1 && f2.numberMeasurements() == 0);

                f1.setMeasurementTitle("new title", m);
                try (Measurement fromFile = f1.measurement(0)) {
                    check("added Measurement is the one in the file",
                          "new title".equals(m.title()) && "new title".equals(fromFile.title()));
                }

                final double sum = m.gammaCountSum();
                f1.close();
                check("added Measurement still valid after its file closed",
                      sum > 0.0 && m.gammaCountSum() == sum && m.numberGammaChannels() == 32);
                m.close();

                // Adding a clone of a file's measurement is fine
                try (Measurement other = makeMeasurement(32, 0.0f, 3.0f, "Det2", 1)) {
                    f2.addMeasurement(other, true);
                    try (Measurement copy = other.clone_()) {
                        copy.setDetectorName("Det3");
                        f2.addMeasurement(copy, true);
                    }
                    check("clone of an added measurement can be added", f2.numberMeasurements() == 2);
                }
            }
        });

        runTest("adding measurements with the same sample and detector", () -> {
            try (SpecFile f = new SpecFile()) {
                try (Measurement a = makeMeasurement(16, 0.0f, 1.0f, "Det", 1);
                     Measurement b = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    a.setTitle("first");
                    b.setTitle("second");
                    f.addMeasurement(a, true);
                    f.addMeasurement(b, true);
                    check("both added", f.numberMeasurements() == 2);
                    check("wrappers refer to their own measurement",
                          "first".equals(a.title()) && "second".equals(b.title()));
                    f.setMeasurementTitle("second, renamed", b);
                    boolean found = false;
                    for (int i = 0; i < f.numberMeasurements(); i++) {
                        try (Measurement m = f.measurement(i)) {
                            found |= "second, renamed".equals(m.title());
                        }
                    }
                    check("file modifies the right measurement", found && "first".equals(a.title()));
                }
            }
        });

        runTest("adding a neutron-only measurement that cleanup merges away", () -> {
            try (SpecFile f = new SpecFile()) {
                try (Measurement g = makeMeasurement(16, 0.0f, 1.0f, "Gamma", 1)) {
                    g.setStartTimeMicroseconds(1600000000000000L);
                    f.addMeasurement(g, true);
                }
                Measurement n = new Measurement();
                n.setDetectorName("Neutron");
                n.setSampleNumber(1);
                n.setStartTimeMicroseconds(1600000000000000L);
                n.setGammaCounts(new float[0], 11.0f, 11.0f);  // same duration as the gamma measurement
                n.setNeutronCounts(new float[] {42.0f}, 11.0f);
                f.addMeasurement(n, true);
                boolean closed = false;
                try {
                    n.sampleNumber();
                } catch (IllegalStateException e) {
                    closed = true;
                }
                System.out.println("    neutron measurement " + (closed ? "was merged" : "kept separately")
                                   + "; file has " + f.numberMeasurements() + " measurement(s)");
                check("file has the neutron counts", f.neutronCountsSum() == 42.0);
                check("neutron wrapper closed if, and only if, it was merged",
                      closed == (f.numberMeasurements() == 1));
                if (!closed) {
                    check("neutron wrapper usable", n.neutronCountSum() == 42.0);
                }
                n.close();
            }
        });

        runTest("adding a Measurement that belongs to a loaded file", () -> {
            if (testFile == null) {
                System.out.println("  (skipped: no test file)");
                return;
            }
            try (SpecFile src = new SpecFile(); SpecFile dest = new SpecFile()) {
                src.loadFile(testFile);
                final int nsrc = src.numberMeasurements();
                try (Measurement r = src.measurement(0)) {
                    checkThrows("adding it to another file rejected", IllegalArgumentException.class,
                                () -> dest.addMeasurement(r, true));
                    checkThrows("adding it to its own file rejected", IllegalArgumentException.class,
                                () -> src.addMeasurement(r, true));

                    try (Measurement copy = r.clone_()) {
                        dest.addMeasurement(copy, true);
                    }
                    check("clone added", dest.numberMeasurements() == 1);
                    check("source file intact", src.numberMeasurements() == nsrc);
                }
            }
            try (SpecFile dest = new SpecFile()) {
                Measurement r;
                try (SpecFile src = new SpecFile()) {
                    src.loadFile(testFile);
                    r = src.measurement(0);
                }
                checkThrows("adding a closed file's Measurement rejected", IllegalArgumentException.class,
                            () -> dest.addMeasurement(r, true));
                r.close();
                checkThrows("adding a closed Measurement throws", IllegalStateException.class,
                            () -> dest.addMeasurement(r, true));
            }
        });

        runTest("energy calibration errors become Java exceptions", () -> {
            try (EnergyCalibration cal = new EnergyCalibration()) {
                check("new calibration is InvalidEquationType", cal.type() == EnergyCalType.InvalidEquationType);
                checkThrows("lowerEnergy of unset cal", SpecUtilsException.class, () -> cal.lowerEnergy());
                checkThrows("upperEnergy of unset cal", SpecUtilsException.class, () -> cal.upperEnergy());
                checkThrows("channelForEnergy of unset cal", SpecUtilsException.class, () -> cal.channelForEnergy(10.0));
                checkThrows("energyForChannel of unset cal", SpecUtilsException.class, () -> cal.energyForChannel(1.0));
                check("channelEnergies of unset cal is empty", cal.channelEnergies().length == 0);
                checkThrows("setPolynomial with too few coefficients", SpecUtilsException.class,
                            () -> cal.setPolynomial(16, new float[] {1.0f}, null));
                checkThrows("setPolynomial with an odd deviation-pair array", IllegalArgumentException.class,
                            () -> cal.setPolynomial(16, new float[] {0.0f, 1.0f}, new float[] {1.0f}));
            }

            try (Measurement m = new Measurement()) {
                check("new Measurement energyBounds empty", m.energyBounds().length == 0);
                EnergyCalibration cal = m.energyCalibration();
                if (cal != null) {
                    checkThrows("lowerEnergy of new Measurement's cal", SpecUtilsException.class,
                                () -> cal.lowerEnergy());
                    cal.close();
                }
            }

            try (EnergyCalibration cal = new EnergyCalibration()) {
                cal.setLowerChannelEnergy(4, new float[] {0.0f, 10.0f, 20.0f, 30.0f, 40.0f});
                check("lower channel energy cal set", cal.type() == EnergyCalType.LowerChannelEdge
                                                      && cal.numberChannels() == 4);
                check("energyForChannel in range", cal.energyForChannel(2.0) == 20.0);
                check("channelForEnergy in range", Math.abs(cal.channelForEnergy(15.0) - 1.5) < 1.0E-6);
                checkThrows("energyForChannel past the end", SpecUtilsException.class,
                            () -> cal.energyForChannel(10.0));
                checkThrows("energyForChannel negative", SpecUtilsException.class,
                            () -> cal.energyForChannel(-1.0));
                checkThrows("energyForChannel NaN", SpecUtilsException.class,
                            () -> cal.energyForChannel(Double.NaN));
                checkThrows("channelForEnergy past the end", SpecUtilsException.class,
                            () -> cal.channelForEnergy(1000.0));
                checkThrows("channelForEnergy below the start", SpecUtilsException.class,
                            () -> cal.channelForEnergy(-5.0));
            }
        });

        runTest("sumMeasurements with bad input does not crash", () -> {
            if (testFile == null) {
                System.out.println("  (skipped: no test file)");
                return;
            }
            try (SpecFile f = new SpecFile()) {
                f.loadFile(testFile);
                final int sample = f.sampleNumber(0);
                final String det = f.detectorName(0);
                try (Measurement sum = f.sumMeasurements(new int[] {sample}, new String[] {det})) {
                    check("valid sum", sum != null && sum.gammaCountSum() > 0.0);
                }
                check("no samples gives null", f.sumMeasurements(new int[0], new String[] {det}) == null);
                check("no detectors gives null", f.sumMeasurements(new int[] {sample}, new String[0]) == null);
                check("null arrays give null", f.sumMeasurements(null, null) == null);
                try {
                    Measurement bad = f.sumMeasurements(new int[] {sample}, new String[] {"NoSuchDetector"});
                    check("unknown detector gives null", bad == null);
                    if (bad != null) bad.close();
                } catch (SpecUtilsException e) {
                    check("unknown detector throws SpecUtilsException", true);
                }
                try {
                    Measurement bad = f.sumMeasurements(new int[] {-12345}, new String[] {det});
                    check("unknown sample gives null", bad == null);
                    if (bad != null) bad.close();
                } catch (SpecUtilsException e) {
                    check("unknown sample throws SpecUtilsException", true);
                }
            }
        });

        runTest("enum values cross JNI correctly", () -> {
            if (testFile != null) {
                try (SpecFile f = new SpecFile()) {
                    f.loadFile(testFile, ParserType.Auto);
                    check("loadFile(Auto)", f.numberMeasurements() > 0);
                    f.loadFile(testFile, ParserType.N42_2012);
                    check("loadFile(N42_2012)", f.numberMeasurements() > 0);
                    checkThrows("loadFile(Uri) of an N42 file", SpecUtilsException.class,
                                () -> f.loadFile(testFile, ParserType.Uri));

                    // Failing to load a file may have cleared what was previously loaded
                    f.loadFile(testFile, ParserType.Auto);

                    File html = tempPath(".html");
                    f.writeToFile(html.getPath(), SaveSpectrumAsType.HtmlD3);
                    String text = new String(Files.readAllBytes(html.toPath()), StandardCharsets.UTF_8);
                    check("writeToFile(HtmlD3) wrote HTML", text.toLowerCase().contains("<html"));
                    html.delete();

                    File n42 = tempPath(".n42");
                    f.writeToFile(n42.getPath(), SaveSpectrumAsType.N42_2012);
                    text = new String(Files.readAllBytes(n42.toPath()), StandardCharsets.UTF_8);
                    check("writeToFile(N42_2012) wrote N42-2012", text.contains("RadInstrumentData"));
                    checkThrows("writeToFile does not overwrite", SpecUtilsException.class,
                                () -> f.writeToFile(n42.getPath(), SaveSpectrumAsType.N42_2012));
                    n42.delete();

                    File bad = tempPath(".dat");
                    checkThrows("writeToFile(NumTypes)", SpecUtilsException.class,
                                () -> f.writeToFile(bad.getPath(), SaveSpectrumAsType.NumTypes));
                    bad.delete();
                }
            }

            try (SpecFile f = new SpecFile()) {
                for (DetectorType t : new DetectorType[] {DetectorType.Exploranium, DetectorType.KromekD3S,
                                                          DetectorType.Sam950, DetectorType.Unknown}) {
                    f.setDetectorType(t);
                    check("detector type round trip " + t, f.detectorType() == t);
                }

                Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1);
                m.setSourceType(SourceType.Calibration);
                check("measurement source type round trip", m.sourceType() == SourceType.Calibration);
                f.addMeasurement(m, true);
                f.setMeasurementSourceType(SourceType.Background, m);
                check("file sets measurement source type", m.sourceType() == SourceType.Background);
                m.close();
            }
        });

        runTest("changing a file's Measurement", () -> {
            try (SpecFile f = new SpecFile()) {
                Measurement added = makeMeasurement(16, 0.0f, 1.0f, "Det", 1);
                f.addMeasurement(added, true);
                added.setTitle("after adding");
                try (Measurement r = f.measurement(0)) {
                    check("change made through the added Measurement", "after adding".equals(r.title()));
                    try (Measurement copy = r.clone_()) {
                        copy.setTitle("copy");
                        check("changing a clone does not change the file", "after adding".equals(r.title()));
                    }
                    r.setTitle("edited");
                    r.setSampleNumber(101);
                    final float[] counts = new float[16];
                    counts[3] = 10.0f;
                    r.setGammaCounts(counts, 1.0f, 1.0f);
                }
                f.cleanup(true, false);
                check("file has the changes after cleanup",
                      f.sampleNumber(0) == 101 && f.gammaCountSum() == 10.0);
                try (Measurement r = f.measurement(101, "Det")) {
                    check("changed Measurement is found by its new sample number",
                          r != null && "edited".equals(r.title()));
                }
                check("removed from the file", f.removeMeasurement(added, true) && f.numberMeasurements() == 0);
                added.setTitle("after removing");
                check("removed Measurement is still usable", "after removing".equals(added.title()));
                added.close();
            }
        });

        runTest("energyCalibration() outlives its Measurement", () -> {
            EnergyCalibration cal;
            try (Measurement m = makeMeasurement(16, 0.0f, 2.0f, "Det", 1)) {
                cal = m.energyCalibration();
                try (EnergyCalibration replacement = new EnergyCalibration()) {
                    replacement.setPolynomial(16, new float[] {0.0f, 5.0f}, null);
                    replacement.toCountedRef();
                    m.setEnergyCalibration(replacement);
                }
                try (EnergyCalibration now = m.energyCalibration()) {
                    check("measurement has the new calibration", now.coefficients()[1] == 5.0f);
                }
            }
            check("old calibration still valid", cal.coefficients()[1] == 2.0f && cal.upperEnergy() == 32.0f);
            cal.close();

            if (testFile != null) {
                EnergyCalibration fileCal;
                try (SpecFile f = new SpecFile()) {
                    f.loadFile(testFile);
                    try (Measurement m = f.measurement(0)) {
                        fileCal = m.energyCalibration();
                    }
                }
                check("file calibration valid after file closed",
                      fileCal != null && fileCal.numberChannels() > 0 && fileCal.upperEnergy() > 0.0f);
                if (fileCal != null) fileCal.close();
            }
        });

        runTest("string handling", () -> {
            try (SpecFile f = new SpecFile()) {
                f.setRemarks(new String[] {"a", "b"});
                check("setRemarks", f.numberRemarks() == 2 && "b".equals(f.remark(1)));
                f.setRemarks(new String[0]);
                check("setRemarks(empty) clears", f.numberRemarks() == 0);
                f.setRemarks(new String[] {"a"});
                f.setRemarks(null);
                f.addRemark(null);
                check("null remarks are ignored", f.numberRemarks() == 1);
                f.setFilename("name");
                f.setFilename(null);
                check("null filename is ignored", "name".equals(f.filename()));
                f.setRemarks(new String[] {null, "x"});
                check("null remark becomes empty", f.numberRemarks() == 2 && "".equals(f.remark(0)));
                check("remark(-1) is null", f.remark(-1) == null);
                check("detectorName(-1) is null", f.detectorName(-1) == null);
                check("measurement(-1) is null", f.measurement(-1) == null);
                f.setUuid(null);
                check("null setter value becomes empty", "".equals(f.uuid()));
                checkThrows("filename with NUL rejected", IllegalArgumentException.class,
                            () -> f.loadFile("abc\u0000def.n42"));
                check("measurement(sample, null) is null", f.measurement(1, null) == null);

                // Characters outside the BMP must be passed as standard UTF-8, not Java's modified UTF-8
                final String unicode = "Größe µSv/h 中 😀 end";
                f.addRemark(unicode);
                check("unicode remark round trip", unicode.equals(f.remark(f.numberRemarks() - 1)));

                try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    m.setTitle(unicode);
                    m.setPcfTag('é');
                    check("pcf tag round trip (no sign extension)", m.pcfTag() == 'é');
                    checkThrows("multi-byte pcf tag rejected", IllegalArgumentException.class,
                                () -> m.setPcfTag('Ā'));
                    check("unicode title round trip", unicode.equals(m.title()));
                    f.addMeasurement(m, true);
                }

                File n42 = tempPath(".n42");
                f.writeToFile(n42.getPath(), SaveSpectrumAsType.N42_2012);
                byte[] bytes = Files.readAllBytes(n42.toPath());
                check("unicode written to file as standard UTF-8",
                      contains(bytes, unicode.getBytes(StandardCharsets.UTF_8)));
                try (SpecFile reloaded = new SpecFile()) {
                    reloaded.loadFile(n42.getPath());
                    boolean found = false;
                    for (int i = 0; i < reloaded.numberRemarks(); i++) {
                        found |= unicode.equals(reloaded.remark(i));
                    }
                    check("unicode remark survives a file round trip", found);
                }
                n42.delete();
            }

            // File paths must be passed as standard UTF-8, too
            File dir = Files.createTempDirectory("specutils_jni_\u00e9_\uD83D\uDE00").toFile();
            File unicodePath = new File(dir, "spec \u00b5 \uD83D\uDE00.n42");
            try (SpecFile f = new SpecFile()) {
                try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    f.addMeasurement(m, true);
                }
                f.writeToFile(unicodePath.getPath(), SaveSpectrumAsType.N42_2012);
                check("wrote file with a unicode path", unicodePath.exists());
                try (SpecFile g = new SpecFile()) {
                    g.loadFile(unicodePath.getPath());
                    check("loaded file with a unicode path", g.numberMeasurements() == 1);
                }
            } finally {
                unicodePath.delete();
                dir.delete();
            }

            // Spectrum files often hold Latin-1 text; invalid UTF-8 bytes are decoded as Latin-1
            File spe = tempPath(".spe");
            try (FileOutputStream out = new FileOutputStream(spe)) {
                out.write(("$SPEC_ID:\r\nLatin-1 test\r\n$SPEC_REM:\r\nTemp 20 ").getBytes(StandardCharsets.US_ASCII));
                out.write(new byte[] {(byte) 0xB0});
                StringBuilder rest = new StringBuilder("C\r\n$MEAS_TIM:\r\n10 10\r\n$ENER_FIT:\r\n0 1\r\n");
                rest.append("$DATA:\r\n0 15\r\n");
                for (int i = 0; i < 16; i++) rest.append(i + 1).append("\r\n");
                out.write(rest.toString().getBytes(StandardCharsets.US_ASCII));
            }
            try (SpecFile f = new SpecFile()) {
                f.loadFile(spe.getPath(), ParserType.SpeIaea);
                boolean found = false;
                List<String> all = new ArrayList<>();
                for (int i = 0; i < f.numberRemarks(); i++) all.add(f.remark(i));
                try (Measurement m = f.measurement(0)) {
                    for (int i = 0; m != null && i < m.numberRemarks(); i++) all.add(m.remark(i));
                }
                for (String r : all) found |= r.contains("Temp 20 °C");
                check("Latin-1 remark decoded", found);
                if (!found) System.out.println("    remarks: " + all);
            }
            spe.delete();
        });

        runTest("removeMeasurement", () -> {
            try (SpecFile f = new SpecFile(); SpecFile other = new SpecFile()) {
                for (int i = 0; i < 3; i++) {
                    try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", i + 1)) {
                        f.addMeasurement(m, true);
                    }
                }
                try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    other.addMeasurement(m, true);
                }

                try (Measurement m = f.measurement(1); Measurement foreign = other.measurement(0);
                     Measurement owned = new Measurement()) {
                    final double sum = m.gammaCountSum();
                    check("remove a measurement of another file fails",
                          !f.removeMeasurement(foreign, true) && f.numberMeasurements() == 3);
                    check("remove an owned measurement fails", !f.removeMeasurement(owned, true));
                    check("remove(null) fails", !f.removeMeasurement(null, true));
                    check("remove succeeds", f.removeMeasurement(m, true) && f.numberMeasurements() == 2);
                    check("removed measurement still valid", m.gammaCountSum() == sum);
                    check("second remove fails", !f.removeMeasurement(m, true) && f.numberMeasurements() == 2);
                }
            }
        });

        runTest("setEqual and misc argument checks", () -> {
            try (SpecFile a = new SpecFile(); SpecFile b = new SpecFile()) {
                try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    a.addMeasurement(m, true);
                }
                a.setEqual(a);
                b.setEqual(a);
                check("setEqual copies", b.numberMeasurements() == 1 && a.numberMeasurements() == 1);

                try (Measurement m = makeMeasurement(16, 0.0f, 1.0f, "Det", 1)) {
                    checkThrows("gammaChannelsSum negative channel", IllegalArgumentException.class,
                                () -> m.gammaChannelsSum(-1, 4));
                    check("gammaChannelsSum", m.gammaChannelsSum(0, 1) == 3.0);
                    check("gammaChannelsSum to the last channel",
                          m.gammaChannelsSum(0, -1) == m.gammaCountSum());
                    check("combining less than two channels does nothing",
                          m.combineGammaChannels(1) && m.combineGammaChannels(0)
                          && m.combineGammaChannels(-1) && m.numberGammaChannels() == 16);
                    check("combineGammaChannels(2)", m.combineGammaChannels(2) && m.numberGammaChannels() == 8);
                    check("energyBounds consistent with channels", m.energyBounds().length == 9);
                }
            }
        });

        runTest("concurrent close while in use", () -> {
            for (int iter = 0; iter < 20; iter++) {
                final SpecFile f = new SpecFile();
                for (int i = 0; i < 4; i++) {
                    try (Measurement m = makeMeasurement(64, 0.0f, 1.0f, "Det", i + 1)) {
                        f.addMeasurement(m, true);
                    }
                }
                final Measurement shared = f.measurement(0);
                final AtomicBoolean stop = new AtomicBoolean(false);
                final AtomicReference<Throwable> failure = new AtomicReference<>();
                List<Thread> threads = new ArrayList<>();
                for (int t = 0; t < 4; t++) {
                    Thread th = new Thread(() -> {
                        while (!stop.get()) {
                            try {
                                f.numberMeasurements();
                                try (Measurement m = f.measurement(1)) {
                                    if (m != null) m.gammaChannelCounts();
                                }
                                shared.gammaChannelCounts();
                                shared.energyBounds();
                            } catch (IllegalStateException e) {
                                // expected once closed
                            } catch (Throwable e) {
                                failure.compareAndSet(null, e);
                                return;
                            }
                        }
                    });
                    threads.add(th);
                    th.start();
                }
                Thread.sleep(2);
                f.close();
                shared.close();
                Thread.sleep(2);
                stop.set(true);
                for (Thread th : threads) th.join();
                if (failure.get() != null) {
                    check("no unexpected exception from concurrent use: " + failure.get(), false);
                    return;
                }
            }
            check("no crash or unexpected exception with concurrent close", true);
        });
    }

    static String findTestFile(String[] args) {
        if (args.length > 0) return args[0];
        String[] candidates = {
            "../../../bindings/python/examples/passthrough.n42",
            "../../bindings/python/examples/passthrough.n42",
            "../bindings/python/examples/passthrough.n42",
        };
        for (String c : candidates) {
            if (new java.io.File(c).exists()) return c;
        }
        return null;
    }
}
