package gov.sandia.specutils;

import gov.sandia.specutils.internal.HandleCleaner;
import gov.sandia.specutils.internal.HandleCleaner.Registration;
import gov.sandia.specutils.internal.Native;

/**
 * A parsed (or under-construction) gamma spectrum file containing one or
 * more {@link Measurement} records plus file-level metadata.
 *
 * <p>Measurements returned by {@link #measurement(int)} are reference-counted:
 * they stay valid after this SpecFile is modified or closed. Prefer changing
 * them through this class's {@code setMeasurement...} methods (see
 * {@link Measurement}).
 *
 * <p>Instances are thread-safe; each method holds this object's lock while it
 * uses the native object.
 *
 * <h3>Example</h3>
 * <pre>{@code
 * try (SpecFile f = new SpecFile()) {
 *     f.loadFile("detector.n42");
 *     for (int i = 0; i < f.numberMeasurements(); i++) {
 *         try (Measurement m = f.measurement(i)) {
 *             System.out.println(m.liveTime());
 *         }
 *     }
 *     f.writeToFile("detector.pcf", SaveSpectrumAsType.Pcf);
 * }
 * }</pre>
 */
public final class SpecFile implements AutoCloseable {

    static { Native.init(); }

    // Lock taken (after both objects' locks are ordered) when two SpecFiles have the same identity
    // hash code, so setEqual can lock both without risking a deadlock.
    private static final Object TIE_LOCK = new Object();

    long handle;
    private final Registration cleanerRegistration;
    private final Object cleanerOwner = new Object();

    public SpecFile() {
        this(createHandle());
    }

    /** Internal: adopts (takes ownership of) a native SpecFile handle. */
    private SpecFile(long adoptedHandle) {
        this.handle = adoptedHandle;
        final long h = adoptedHandle;
        this.cleanerRegistration = HandleCleaner.register(cleanerOwner, () -> {
            if (h != 0L) Native.specFileDestroy(h);
        });
    }

    private static long createHandle() {
        final long h = Native.specFileCreate();
        if (h == 0L) {
            throw new SpecUtilsException("specFileCreate returned null");
        }
        return h;
    }

    /** Creates a deep copy of this SpecFile. */
    public synchronized SpecFile cloneFile() {
        throwIfClosed();
        final long h = Native.specFileClone(handle);
        if (h == 0L) throw new SpecUtilsException("specFileClone returned null");
        return new SpecFile(h);
    }

    /** Makes this SpecFile a copy of {@code other}. */
    public void setEqual(SpecFile other) {
        if (other == null) throw new IllegalArgumentException("other");
        if (other == this) {
            synchronized (this) {
                throwIfClosed();
            }
            return;
        }

        // Lock both files in a consistent order, so a.setEqual(b) and b.setEqual(a) on two
        // threads can not deadlock.
        final int thisHash = System.identityHashCode(this);
        final int otherHash = System.identityHashCode(other);
        final SpecFile first = (thisHash <= otherHash) ? this : other;
        final SpecFile second = (first == this) ? other : this;
        if (thisHash == otherHash) {
            synchronized (TIE_LOCK) {
                setEqualLocked(first, second, other);
            }
        } else {
            setEqualLocked(first, second, other);
        }
    }

    private void setEqualLocked(SpecFile first, SpecFile second, SpecFile source) {
        synchronized (first) {
            synchronized (second) {
                throwIfClosed();
                source.throwIfClosed();
                Native.specFileSetEqual(handle, source.handle);
            }
        }
    }

    public synchronized void reset() {
        throwIfClosed();
        Native.specFileReset(handle);
    }

    // ===== File I/O =====

    public synchronized void loadFile(String filename) {
        throwIfClosed();
        if (filename == null) throw new IllegalArgumentException("filename");
        if (!Native.specFileLoadFile(handle, filename)) {
            throw new SpecUtilsException("loadFile failed for '" + filename + "'");
        }
    }

    /** @throws SpecUtilsException if parsing fails, or {@code type} is not supported by this build. */
    public synchronized void loadFile(String filename, ParserType type) {
        throwIfClosed();
        if (filename == null) throw new IllegalArgumentException("filename");
        if (!Native.specFileLoadFileFromFormat(handle, filename, NativeEnums.toNative(type))) {
            throw new SpecUtilsException("loadFile(" + type + ") failed for '" + filename + "'");
        }
    }

    /**
     * Writes this file in the given format. An existing file is never
     * overwritten.
     * @throws SpecUtilsException if writing fails (including if
     *         {@code filename} already exists), or {@code type} is not
     *         supported by this build.
     */
    public synchronized void writeToFile(String filename, SaveSpectrumAsType type) {
        throwIfClosed();
        if (filename == null) throw new IllegalArgumentException("filename");
        final int nativeType = NativeEnums.toNative(type);
        final boolean existed = new java.io.File(filename).exists();
        if (!Native.specFileWriteToFile(handle, filename, nativeType)) {
            throw new SpecUtilsException("writeToFile(" + type + ") failed for '" + filename + "'"
                + (existed ? " (the file already exists; existing files are not overwritten)" : ""));
        }
    }

    // ===== File-level queries =====

    public synchronized boolean passthrough()     { throwIfClosed(); return Native.specFilePassthrough(handle); }
    public synchronized int numberMeasurements()  { throwIfClosed(); return Native.specFileNumberMeasurements(handle); }
    public synchronized int numberGammaChannels() { throwIfClosed(); return Native.specFileNumberGammaChannels(handle); }
    public synchronized boolean modified()        { throwIfClosed(); return Native.specFileModified(handle); }
    public synchronized int memorySize()          { throwIfClosed(); return Native.specFileMemorySize(handle); }

    public synchronized int numberDetectors()                { throwIfClosed(); return Native.specFileNumberDetectors(handle); }
    public synchronized String detectorName(int i)           { throwIfClosed(); return Native.specFileDetectorName(handle, i); }
    public synchronized int numberGammaDetectors()           { throwIfClosed(); return Native.specFileNumberGammaDetectors(handle); }
    public synchronized String gammaDetectorName(int i)      { throwIfClosed(); return Native.specFileGammaDetectorName(handle, i); }
    public synchronized int numberNeutronDetectors()         { throwIfClosed(); return Native.specFileNumberNeutronDetectors(handle); }
    public synchronized String neutronDetectorName(int i)    { throwIfClosed(); return Native.specFileNeutronDetectorName(handle, i); }

    public synchronized int numberSamples()      { throwIfClosed(); return Native.specFileNumberSamples(handle); }
    public synchronized int sampleNumber(int i)  { throwIfClosed(); return Native.specFileSampleNumber(handle, i); }

    public synchronized int numberRemarks()          { throwIfClosed(); return Native.specFileNumberRemarks(handle); }
    public synchronized String remark(int i)         { throwIfClosed(); return Native.specFileRemark(handle, i); }
    public synchronized int numberParseWarnings()    { throwIfClosed(); return Native.specFileNumberParseWarnings(handle); }
    public synchronized String parseWarning(int i)   { throwIfClosed(); return Native.specFileParseWarning(handle, i); }

    public synchronized float sumGammaLiveTime()  { throwIfClosed(); return Native.specFileSumGammaLiveTime(handle); }
    public synchronized float sumGammaRealTime()  { throwIfClosed(); return Native.specFileSumGammaRealTime(handle); }
    public synchronized double gammaCountSum()    { throwIfClosed(); return Native.specFileGammaCountSum(handle); }
    public synchronized double neutronCountsSum() { throwIfClosed(); return Native.specFileNeutronCountsSum(handle); }

    public synchronized String filename()                { throwIfClosed(); return Native.specFileFilename(handle); }
    public synchronized String uuid()                    { throwIfClosed(); return Native.specFileUuid(handle); }
    public synchronized String measurementLocationName() { throwIfClosed(); return Native.specFileMeasurementLocationName(handle); }
    public synchronized String measurementOperator()     { throwIfClosed(); return Native.specFileMeasurementOperator(handle); }
    public synchronized String instrumentType()          { throwIfClosed(); return Native.specFileInstrumentType(handle); }
    public synchronized String manufacturer()            { throwIfClosed(); return Native.specFileManufacturer(handle); }
    public synchronized String instrumentModel()         { throwIfClosed(); return Native.specFileInstrumentModel(handle); }
    public synchronized String instrumentId()            { throwIfClosed(); return Native.specFileInstrumentId(handle); }

    public synchronized DetectorType detectorType() {
        throwIfClosed();
        return NativeEnums.fromNative(DetectorType.class, Native.specFileDetectorType(handle));
    }

    public synchronized boolean hasGpsInfo()             { throwIfClosed(); return Native.specFileHasGpsInfo(handle); }
    public synchronized double meanLatitude()            { throwIfClosed(); return Native.specFileMeanLatitude(handle); }
    public synchronized double meanLongitude()           { throwIfClosed(); return Native.specFileMeanLongitude(handle); }
    public synchronized boolean containsDerivedData()    { throwIfClosed(); return Native.specFileContainsDerivedData(handle); }
    public synchronized boolean containsNonDerivedData() { throwIfClosed(); return Native.specFileContainsNonDerivedData(handle); }

    // ===== Measurement access =====

    /**
     * Returns a reference-counted wrapper around the measurement at the given index.
     * The returned Measurement keeps the underlying measurement alive, so it stays valid even after
     * this SpecFile is modified or closed; {@link Measurement#close()} it when done.
     * @return null if {@code index} is out of range.
     */
    public synchronized Measurement measurement(int index) {
        throwIfClosed();
        long ref = Native.specFileGetMeasurementRefByIndex(handle, index);
        if (ref == 0L) return null;
        return Measurement.fromRef(ref, this);
    }

    /**
     * Returns a reference-counted wrapper around the measurement with the given sample
     * number and detector name (see {@link #measurement(int)}).
     * @return null if no such measurement exists, or {@code detectorName} is null.
     */
    public synchronized Measurement measurement(int sampleNumber, String detectorName) {
        throwIfClosed();
        long ref = Native.specFileGetMeasurementRefBySampleDet(handle, sampleNumber, detectorName);
        if (ref == 0L) return null;
        return Measurement.fromRef(ref, this);
    }

    /**
     * Creates a new owned Measurement that is the sum of the measurements
     * matching the given sample numbers and detector names. Returns null
     * if no measurements match, or either array is null or empty.
     * @throws SpecUtilsException if a sample number or detector name is
     *         invalid (some versions of the native library return null
     *         instead).
     */
    public synchronized Measurement sumMeasurements(int[] sampleNumbers, String[] detectorNames) {
        throwIfClosed();
        long mh = Native.specFileSumMeasurements(handle, sampleNumbers, detectorNames);
        if (mh == 0L) return null;
        return new Measurement(mh);
    }

    /**
     * Transfers ownership of {@code m} to this SpecFile.
     *
     * <p>{@code m} must be a Measurement you own (one created with
     * {@code new Measurement()}, {@link Measurement#clone_()} or
     * {@link #sumMeasurements}) that has not been added to a SpecFile before;
     * to add a measurement that came from a SpecFile (even if it has been
     * removed from it), add a {@link Measurement#clone_()} of it.
     *
     * <p>On success {@code m} becomes a reference-counted handle
     * to the measurement now held by this SpecFile (just like one returned by
     * {@link #measurement(int)}), so it can still be passed to the
     * {@code setMeasurement...} methods; {@link Measurement#close()} it when
     * done. If the SpecFile did not keep the measurement as a separate record
     * (with {@code doCleanup}, a neutron-only measurement may be merged into
     * the gamma measurement of the same sample), {@code m} is closed instead.
     * On failure, {@code m} is unchanged and still owned by you.
     *
     * @throws IllegalArgumentException if {@code m} is not an owned measurement.
     * @throws SpecUtilsException if the measurement could not be added.
     */
    public synchronized void addMeasurement(Measurement m, boolean doCleanup) {
        throwIfClosed();
        if (m == null) throw new IllegalArgumentException("measurement");
        synchronized (m) {
            m.throwIfClosed();
            if (!m.isOwned()) {
                throw new IllegalArgumentException("addMeasurement: the Measurement belongs to (or was"
                    + " removed from) a SpecFile; add a clone_() of it instead");
            }
            // Throws (leaving m owned by the caller) if the file did not take the measurement.
            final long ref = Native.specFileAddMeasurement(handle, m.handle, doCleanup);
            m.ownershipTransferredToFile((ref == -1L) ? 0L : ref);
        }
    }

    /**
     * Removes {@code m} from this SpecFile. {@code m} itself (and any other
     * reference to the measurement) stays valid.
     * @return false if {@code m} is null, closed, or not held by this SpecFile.
     */
    public synchronized boolean removeMeasurement(Measurement m, boolean doCleanup) {
        throwIfClosed();
        if (m == null) return false;
        synchronized (m) {
            if (m.handle == 0L || m.isOwned()) return false;  // an owned measurement is in no file
            return Native.specFileRemoveMeasurement(handle, m.handle, doCleanup);
        }
    }

    public synchronized void cleanup(boolean dontChangeSampleNumbers, boolean reorderByTime) {
        throwIfClosed();
        Native.specFileCleanup(handle, dontChangeSampleNumbers, reorderByTime);
    }

    // ===== File-level mutators =====
    // (A null filename, remark, or array is ignored; for the others a null String sets the value to
    //  empty.  An empty array clears the list.)

    public synchronized void setFilename(String s)                { throwIfClosed(); if (s != null) Native.specFileSetFilename(handle, s); }
    public synchronized void setRemarks(String[] remarks)         { throwIfClosed(); Native.specFileSetRemarks(handle, remarks); }
    public synchronized void addRemark(String s)                  { throwIfClosed(); if (s != null) Native.specFileAddRemark(handle, s); }
    public synchronized void setParseWarnings(String[] warnings)  { throwIfClosed(); Native.specFileSetParseWarnings(handle, warnings); }
    public synchronized void setUuid(String s)                    { throwIfClosed(); Native.specFileSetUuid(handle, s); }
    public synchronized void setLaneNumber(int n)                 { throwIfClosed(); Native.specFileSetLaneNumber(handle, n); }
    public synchronized void setMeasurementLocationName(String s) { throwIfClosed(); Native.specFileSetMeasurementLocationName(handle, s); }
    public synchronized void setInspection(String s)              { throwIfClosed(); Native.specFileSetInspection(handle, s); }
    public synchronized void setInstrumentType(String s)          { throwIfClosed(); Native.specFileSetInstrumentType(handle, s); }
    public synchronized void setDetectorType(DetectorType t)      { throwIfClosed(); Native.specFileSetDetectorType(handle, NativeEnums.toNative(t)); }
    public synchronized void setManufacturer(String s)            { throwIfClosed(); Native.specFileSetManufacturer(handle, s); }
    public synchronized void setInstrumentModel(String s)         { throwIfClosed(); Native.specFileSetInstrumentModel(handle, s); }
    public synchronized void setInstrumentId(String s)            { throwIfClosed(); Native.specFileSetInstrumentId(handle, s); }

    public synchronized boolean changeDetectorName(String oldName, String newName) {
        throwIfClosed();
        return Native.specFileChangeDetectorName(handle, oldName, newName);
    }

    public synchronized boolean setEnergyCalibrationFromCALpFile(String calpPath) {
        throwIfClosed();
        if (calpPath == null) throw new IllegalArgumentException("calpPath");
        return Native.specFileSetEnergyCalibrationFromCALpFile(handle, calpPath);
    }

    // ===== Per-measurement mutators (only valid for measurements held by THIS SpecFile) =====
    // Each holds m's lock (after this file's) while its handle is in use, so a concurrent
    // m.close() can not free it mid-call.

    public synchronized void setMeasurementLiveTime(float liveTime, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementLiveTime(handle, liveTime, m.handle)) {
                throw new SpecUtilsException("setMeasurementLiveTime: measurement not owned by this SpecFile");
            }
        }
    }

    public synchronized void setMeasurementRealTime(float realTime, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementRealTime(handle, realTime, m.handle)) {
                throw new SpecUtilsException("setMeasurementRealTime: measurement not owned by this SpecFile");
            }
        }
    }

    public synchronized void setMeasurementStartTime(long microsecondsSinceEpoch, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementStartTimeUsecs(handle, microsecondsSinceEpoch, m.handle)) {
                throw new SpecUtilsException("setMeasurementStartTime: not owned");
            }
        }
    }

    public synchronized void setMeasurementStartTime(String dateTime, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementStartTimeStr(handle, dateTime, m.handle)) {
                throw new SpecUtilsException("setMeasurementStartTime(str): parse failure or not owned");
            }
        }
    }

    public synchronized void setMeasurementRemarks(String[] remarks, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementRemarks(handle, remarks, m.handle)) {
                throw new SpecUtilsException("setMeasurementRemarks: not owned");
            }
        }
    }

    public synchronized void setMeasurementSourceType(SourceType type, Measurement m) {
        throwIfClosed();
        final int nativeType = NativeEnums.toNative(type);
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementSourceType(handle, nativeType, m.handle)) {
                throw new SpecUtilsException("setMeasurementSourceType: not owned");
            }
        }
    }

    public synchronized void setMeasurementPosition(double longitude, double latitude,
                                                    long microsecondsSinceEpoch, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementPosition(handle, longitude, latitude,
                    microsecondsSinceEpoch, m.handle)) {
                throw new SpecUtilsException("setMeasurementPosition: not owned");
            }
        }
    }

    public synchronized void setMeasurementTitle(String title, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementTitle(handle, title, m.handle)) {
                throw new SpecUtilsException("setMeasurementTitle: not owned");
            }
        }
    }

    public synchronized void setMeasurementContainedNeutrons(boolean contained, float counts,
                                                             float neutronLiveTime, Measurement m) {
        throwIfClosed();
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            if (!Native.specFileSetMeasurementContainedNeutrons(handle, contained, counts,
                    neutronLiveTime, m.handle)) {
                throw new SpecUtilsException("setMeasurementContainedNeutrons: not owned");
            }
        }
    }

    public synchronized void setMeasurementEnergyCalibration(EnergyCalibration cal, Measurement m) {
        throwIfClosed();
        if (cal == null) {
            throw new IllegalArgumentException("setMeasurementEnergyCalibration: cal is null");
        }
        synchronized (requireNonNull(m)) {
            m.throwIfClosed();
            synchronized (cal) {
                cal.throwIfClosed();
                if (cal.countedRefHandle == 0L) {
                    throw new IllegalArgumentException(
                        "setMeasurementEnergyCalibration requires a counted-ref EnergyCalibration"
                        + " (call toCountedRef())");
                }
                if (!Native.specFileSetMeasurementEnergyCalibration(handle, cal.countedRefHandle, m.handle)) {
                    throw new SpecUtilsException("setMeasurementEnergyCalibration failed");
                }
            }
        }
    }

    @Override
    public synchronized void close() {
        if (handle == 0L) return;
        cleanerRegistration.deregister();
        Native.specFileDestroy(handle);
        handle = 0L;
    }

    /** Caller must hold this object's lock. */
    void throwIfClosed() {
        if (handle == 0L) {
            throw new IllegalStateException("SpecFile has been closed");
        }
    }

    private static Measurement requireNonNull(Measurement m) {
        if (m == null) throw new IllegalArgumentException("measurement");
        return m;
    }
}
