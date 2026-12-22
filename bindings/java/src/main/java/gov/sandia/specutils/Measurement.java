package gov.sandia.specutils;

import gov.sandia.specutils.internal.HandleCleaner;
import gov.sandia.specutils.internal.HandleCleaner.Registration;
import gov.sandia.specutils.internal.Native;

/**
 * A single spectrum record (one detector, one sample interval) within a
 * {@link SpecFile}.
 *
 * <p>Instances are either <i>owned</i> or <i>file-backed</i>:
 * <ul>
 *   <li><b>Owned</b> measurements are created via {@link #Measurement()},
 *       {@link #clone_()} or {@link SpecFile#sumMeasurements}. They can be
 *       modified freely, and added to a SpecFile with
 *       {@link SpecFile#addMeasurement}.</li>
 *   <li><b>File-backed</b> measurements are ones obtained from a SpecFile via
 *       {@link SpecFile#measurement(int)}, or an owned measurement after it
 *       was added to a SpecFile. They are <i>reference-counted</i>: they keep
 *       the underlying measurement alive independent of the SpecFile, so they
 *       remain valid even after the SpecFile is modified or closed. Changing
 *       one changes the SpecFile's measurement, but not the bookkeeping (sample
 *       numbers, detector names, sums, ...) the SpecFile keeps about its
 *       measurements; so when possible use the SpecFile's
 *       {@code setMeasurement...} methods, or else call
 *       {@link SpecFile#cleanup} when you are done making changes.</li>
 * </ul>
 * Either kind should be {@link #close()}d when done.
 *
 * <p>Instances are thread-safe; each method holds this object's lock while it
 * uses the native object.
 */
public final class Measurement implements AutoCloseable {

    static { Native.init(); }

    long handle;
    private boolean ownsHandle;
    // For file-backed measurements: an owning reference-counted handle that keeps the underlying
    // measurement alive (0 for owned measurements).  `handle` is then a view into it.
    private long refHandle;
    // Held to keep the parent SpecFile from being GC'd while in use (not required for lifetime
    // safety any more - the ref handle owns the measurement - but harmless and convenient).
    @SuppressWarnings("unused")
    private final SpecFile parent;
    private Registration cleanerRegistration;
    private final Object cleanerOwner = new Object();

    /** Creates a new owned, empty Measurement. */
    public Measurement() {
        this.handle = Native.measurementCreate();
        if (this.handle == 0L) {
            throw new SpecUtilsException("measurementCreate returned null");
        }
        this.ownsHandle = true;
        this.parent = null;
        this.cleanerRegistration = registerCleaner();
    }

    /** Internal: wraps an existing owned handle (e.g. from clone or sum). */
    Measurement(long ownedHandle) {
        this.handle = ownedHandle;
        this.ownsHandle = true;
        this.refHandle = 0L;
        this.parent = null;
        this.cleanerRegistration = registerCleaner();
    }

    /** Internal: wraps a reference-counted handle obtained from a SpecFile. */
    private Measurement(long viewHandle, long refHandle, SpecFile parent) {
        this.handle = viewHandle;
        this.ownsHandle = false;
        this.refHandle = refHandle;
        this.parent = parent;
        this.cleanerRegistration = registerCleaner();
    }

    /**
     * Wraps a reference-counted measurement handle (from Native.specFileGetMeasurementRef*).
     * The ref keeps the underlying measurement alive, so this wrapper stays valid even after the
     * parent SpecFile is modified or closed.
     */
    static Measurement fromRef(long refHandle, SpecFile parent) {
        final long view = viewFromRef(refHandle);
        return new Measurement(view, refHandle, parent);
    }

    /** Returns the measurement a ref points to; releases the ref and throws if there is none. */
    private static long viewFromRef(long refHandle) {
        final long view;
        try {
            view = Native.measurementPtrFromRef(refHandle);
        } catch (RuntimeException e) {
            Native.countedRefMeasurementDestroy(refHandle);
            throw e;
        }
        if (view == 0L) {
            Native.countedRefMeasurementDestroy(refHandle);
            throw new SpecUtilsException("measurementPtrFromRef returned null");
        }
        return view;
    }

    private Registration registerCleaner() {
        // Capture what this wrapper is responsible for freeing: a reference-counted handle (for
        // file-backed measurements) or, for owned measurements, the measurement itself.
        final long ref = this.refHandle;
        final long ownedHandle = this.ownsHandle ? this.handle : 0L;
        return HandleCleaner.register(cleanerOwner, () -> {
            if (ref != 0L) {
                Native.countedRefMeasurementDestroy(ref);
            } else if (ownedHandle != 0L) {
                Native.measurementDestroy(ownedHandle);
            }
        });
    }

    /**
     * Called by SpecFile.addMeasurement, holding this object's lock, once the
     * SpecFile has taken ownership of the measurement. This wrapper becomes a
     * file-backed reference to it, using {@code fileRef} - a
     * reference-counted handle to the measurement, or 0 if none could be made
     * (in which case this wrapper is closed, without freeing anything).
     */
    void ownershipTransferredToFile(long fileRef) {
        long view = 0L;
        if (fileRef != 0L) {
            try {
                view = viewFromRef(fileRef);
            } catch (RuntimeException e) {
                view = 0L;  // viewFromRef released fileRef
            }
        }

        if (cleanerRegistration != null) {
            cleanerRegistration.deregister();
            cleanerRegistration = null;
        }
        ownsHandle = false;
        if (view == 0L) {
            handle = 0L;
            refHandle = 0L;
            return;
        }
        handle = view;
        refHandle = fileRef;
        cleanerRegistration = registerCleaner();
    }

    /** Caller must hold this object's lock. */
    boolean isOwned() {
        return ownsHandle;
    }

    /** Creates a deep copy, owned by the caller. */
    public synchronized Measurement clone_() {
        throwIfClosed();
        long h = Native.measurementClone(handle);
        if (h == 0L) {
            throw new SpecUtilsException("measurementClone returned null");
        }
        return new Measurement(h);
    }

    public synchronized void reset() {
        throwIfClosed();
        Native.measurementReset(handle);
    }

    public synchronized int memorySize() {
        throwIfClosed();
        return Native.measurementMemorySize(handle);
    }

    // ----- Metadata getters/setters -----

    public synchronized String description()          { throwIfClosed(); return Native.measurementDescription(handle); }
    public synchronized void setDescription(String s) { throwIfClosed(); Native.measurementSetDescription(handle, s); }

    public synchronized String sourceString()          { throwIfClosed(); return Native.measurementSourceString(handle); }
    public synchronized void setSourceString(String s) { throwIfClosed(); Native.measurementSetSourceString(handle, s); }

    public synchronized String title()          { throwIfClosed(); return Native.measurementTitle(handle); }
    public synchronized void setTitle(String s) { throwIfClosed(); Native.measurementSetTitle(handle, s); }

    public synchronized String detectorName()          { throwIfClosed(); return Native.measurementDetectorName(handle); }
    public synchronized void setDetectorName(String s) { throwIfClosed(); Native.measurementSetDetectorName(handle, s); }

    public synchronized String detectorType() { throwIfClosed(); return Native.measurementDetectorType(handle); }

    public synchronized long startTimeMicroseconds() {
        throwIfClosed();
        return Native.measurementStartTimeUsecs(handle);
    }

    public synchronized void setStartTimeMicroseconds(long microsecondsSinceEpoch) {
        throwIfClosed();
        Native.measurementSetStartTimeUsecs(handle, microsecondsSinceEpoch);
    }

    /** Throws {@link SpecUtilsException} if the string cannot be parsed. */
    public synchronized void setStartTimeString(String startTime) {
        throwIfClosed();
        if (!Native.measurementSetStartTimeStr(handle, startTime)) {
            throw new SpecUtilsException("setStartTimeString: could not parse '"
                + startTime + "'");
        }
    }

    public synchronized char pcfTag() { throwIfClosed(); return Native.measurementPcfTag(handle); }

    /** @param c a single-byte (0-255) character. */
    public synchronized void setPcfTag(char c) {
        throwIfClosed();
        if (c > 0xFF) {
            throw new IllegalArgumentException("setPcfTag: tag must be a single-byte character");
        }
        Native.measurementSetPcfTag(handle, c);
    }

    public synchronized int sampleNumber()          { throwIfClosed(); return Native.measurementSampleNumber(handle); }
    public synchronized void setSampleNumber(int n) { throwIfClosed(); Native.measurementSetSampleNumber(handle, n); }

    // ----- Timing & counts -----

    public synchronized float realTime()         { throwIfClosed(); return Native.measurementRealTime(handle); }
    public synchronized float liveTime()         { throwIfClosed(); return Native.measurementLiveTime(handle); }
    public synchronized float neutronLiveTime()  { throwIfClosed(); return Native.measurementNeutronLiveTime(handle); }
    public synchronized double gammaCountSum()   { throwIfClosed(); return Native.measurementGammaCountSum(handle); }
    public synchronized double neutronCountSum() { throwIfClosed(); return Native.measurementNeutronCountSum(handle); }

    public synchronized boolean isOccupied()       { throwIfClosed(); return Native.measurementIsOccupied(handle); }
    public synchronized boolean containedNeutron() { throwIfClosed(); return Native.measurementContainedNeutron(handle); }

    public synchronized int numberGammaChannels() { throwIfClosed(); return Native.measurementNumberGammaChannels(handle); }

    /** @return copy of gamma channel counts; empty array if unset. */
    public synchronized float[] gammaChannelCounts() {
        throwIfClosed();
        return Native.measurementGammaChannelCounts(handle);
    }

    /** @return copy of lower channel energies (length = numChannels + 1), empty if unset. */
    public synchronized float[] energyBounds() {
        throwIfClosed();
        return Native.measurementEnergyBounds(handle);
    }

    public synchronized double gammaIntegral(float lowerEnergy, float upperEnergy) {
        throwIfClosed();
        return Native.measurementGammaIntegral(handle, lowerEnergy, upperEnergy);
    }

    /**
     * @return sum of the counts in channels {@code startBin} through
     *         {@code endBin}, inclusive; a negative {@code endBin}, or one past
     *         the last channel, means the last channel.
     * @throws IllegalArgumentException if {@code startBin} is negative.
     */
    public synchronized double gammaChannelsSum(int startBin, int endBin) {
        throwIfClosed();
        return Native.measurementGammaChannelsSum(handle, startBin, endBin);
    }

    public synchronized int derivedDataProperties() {
        throwIfClosed();
        return Native.measurementDerivedDataProperties(handle);
    }

    public synchronized void setGammaCounts(float[] counts, float liveTime, float realTime) {
        throwIfClosed();
        Native.measurementSetGammaCounts(handle, counts, liveTime, realTime);
    }

    public synchronized void setNeutronCounts(float[] counts, float neutronLiveTime) {
        throwIfClosed();
        Native.measurementSetNeutronCounts(handle, counts, neutronLiveTime);
    }

    /** Combines every {@code nChannel} channels into one; does nothing if {@code nChannel} is less than 2. */
    public synchronized boolean combineGammaChannels(int nChannel) {
        throwIfClosed();
        return Native.measurementCombineGammaChannels(handle, nChannel);
    }

    public synchronized void rebin(EnergyCalibration cal) {
        throwIfClosed();
        if (cal == null) {
            throw new IllegalArgumentException("rebin: cal is null");
        }
        synchronized (cal) {
            cal.throwIfClosed();
            if (cal.countedRefHandle == 0L) {
                throw new IllegalArgumentException("rebin requires a counted-ref EnergyCalibration"
                    + " (call toCountedRef() on it first)");
            }
            if (!Native.measurementRebin(handle, cal.countedRefHandle)) {
                throw new SpecUtilsException("rebin failed");
            }
        }
    }

    public synchronized void setEnergyCalibration(EnergyCalibration cal) {
        throwIfClosed();
        if (cal == null) {
            throw new IllegalArgumentException("setEnergyCalibration: cal is null");
        }
        synchronized (cal) {
            cal.throwIfClosed();
            if (cal.countedRefHandle == 0L) {
                throw new IllegalArgumentException("setEnergyCalibration requires a counted-ref"
                    + " EnergyCalibration (call toCountedRef() on it first)");
            }
            if (!Native.measurementSetEnergyCalibration(handle, cal.countedRefHandle)) {
                throw new SpecUtilsException("measurement setEnergyCalibration failed"
                    + " (wrong channel count or invalid cal)");
            }
        }
    }

    /**
     * Returns this Measurement's energy calibration. The returned wrapper
     * holds its own reference to the calibration, so it stays valid (and
     * unchanged) even if this Measurement's calibration is later replaced, or
     * this Measurement is closed; {@link EnergyCalibration#close()} it when
     * done. Equivalent to {@link #energyCalibrationRef()}.
     * @return null if no calibration is set.
     */
    public synchronized EnergyCalibration energyCalibration() {
        return energyCalibrationRef();
    }

    /**
     * Returns a counted-ref copy of this measurement's energy calibration,
     * owned by the returned wrapper. Use this to keep the calibration
     * alive independently of the Measurement.
     * @return null if measurement has no calibration.
     */
    public synchronized EnergyCalibration energyCalibrationRef() {
        throwIfClosed();
        long crh = Native.measurementEnergyCalibrationRef(handle);
        if (crh == 0L) return null;
        return EnergyCalibration.fromCountedRef(crh);
    }

    // ----- GPS & rates -----

    public synchronized boolean hasGpsInfo() { throwIfClosed(); return Native.measurementHasGpsInfo(handle); }
    public synchronized double latitude()    { throwIfClosed(); return Native.measurementLatitude(handle); }
    public synchronized double longitude()   { throwIfClosed(); return Native.measurementLongitude(handle); }
    public synchronized long positionTimeMicroseconds() {
        throwIfClosed();
        return Native.measurementPositionTimeMicrosec(handle);
    }

    public synchronized void setPosition(double longitude, double latitude, long positionTimeMicroseconds) {
        throwIfClosed();
        Native.measurementSetPosition(handle, longitude, latitude, positionTimeMicroseconds);
    }

    public synchronized float speed()        { throwIfClosed(); return Native.measurementSpeed(handle); }
    public synchronized float doseRate()     { throwIfClosed(); return Native.measurementDoseRate(handle); }
    public synchronized float exposureRate() { throwIfClosed(); return Native.measurementExposureRate(handle); }

    // ----- Status enums -----

    public synchronized OccupancyStatus occupancyStatus() {
        throwIfClosed();
        return NativeEnums.fromNative(OccupancyStatus.class, Native.measurementOccupancyStatus(handle));
    }

    public synchronized void setOccupancyStatus(OccupancyStatus s) {
        throwIfClosed();
        Native.measurementSetOccupancyStatus(handle, NativeEnums.toNative(s));
    }

    public synchronized QualityStatus qualityStatus() {
        throwIfClosed();
        return NativeEnums.fromNative(QualityStatus.class, Native.measurementQualityStatus(handle));
    }

    public synchronized SourceType sourceType() {
        throwIfClosed();
        return NativeEnums.fromNative(SourceType.class, Native.measurementSourceType(handle));
    }

    public synchronized void setSourceType(SourceType s) {
        throwIfClosed();
        Native.measurementSetSourceType(handle, NativeEnums.toNative(s));
    }

    // ----- Remarks & warnings -----

    public synchronized int numberRemarks()         { throwIfClosed(); return Native.measurementNumberRemarks(handle); }
    public synchronized String remark(int index)    { throwIfClosed(); return Native.measurementRemark(handle, index); }

    /** @param remarks the new remarks; null or empty clears them. */
    public synchronized void setRemarks(String[] remarks) {
        throwIfClosed();
        Native.measurementSetRemarks(handle, remarks);
    }

    public synchronized int numberParseWarnings() {
        throwIfClosed();
        return Native.measurementNumberParseWarnings(handle);
    }
    public synchronized String parseWarning(int index) {
        throwIfClosed();
        return Native.measurementParseWarning(handle, index);
    }

    @Override
    public synchronized void close() {
        if (handle == 0L) return;
        if (cleanerRegistration != null) {
            cleanerRegistration.deregister();
            cleanerRegistration = null;
        }
        if (refHandle != 0L) {
            // File-backed measurement: release our reference-counted handle (the underlying
            // measurement is freed once all references and the SpecFile are gone).
            Native.countedRefMeasurementDestroy(refHandle);
        } else if (ownsHandle) {
            Native.measurementDestroy(handle);
        }
        handle = 0L;
        refHandle = 0L;
        ownsHandle = false;
    }

    /** Caller must hold this object's lock. */
    void throwIfClosed() {
        if (handle == 0L) {
            throw new IllegalStateException("Measurement has been closed");
        }
    }
}
