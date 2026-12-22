package gov.sandia.specutils;

import gov.sandia.specutils.internal.HandleCleaner;
import gov.sandia.specutils.internal.HandleCleaner.Registration;
import gov.sandia.specutils.internal.Native;

/**
 * Mapping between gamma channel indices and energies (keV). Wraps the C
 * {@code SpecUtils::EnergyCalibration} object.
 *
 * <p>An EnergyCalibration is in one of two states internally:
 * <ol>
 *   <li><b>Raw-owned</b>: created via {@link #EnergyCalibration()} and
 *       configured via {@code setPolynomial} / {@code setFullRangeFraction}
 *       / {@code setLowerChannelEnergy}. {@link #close()} destroys the
 *       underlying {@code SpecUtils_EnergyCal}.</li>
 *   <li><b>Counted-ref-owned</b>: obtained via
 *       {@link Measurement#energyCalibration()} /
 *       {@link Measurement#energyCalibrationRef()}, or by promoting a
 *       raw-owned calibration via {@link #toCountedRef()}. The wrapper holds
 *       its own reference to the (shared) calibration, so it stays valid even
 *       if the Measurement it came from changes calibration or is closed.
 *       {@link #close()} releases that reference. The calibration can no
 *       longer be modified, since other objects may share it.</li>
 * </ol>
 *
 * Read methods ({@link #type()}, {@link #coefficients()}, etc.) work on
 * both. The channel/energy queries ({@link #channelForEnergy},
 * {@link #energyForChannel}, {@link #lowerEnergy}, {@link #upperEnergy})
 * throw {@link SpecUtilsException} if no calibration is set, or (for
 * lower-channel-edge calibrations) if the input is outside the calibrated
 * range.
 *
 * <p>To attach this calibration to a {@link Measurement}, call
 * {@link #toCountedRef()} to promote to a shared_ptr, then pass it to
 * {@link Measurement#setEnergyCalibration(EnergyCalibration)} or
 * {@link SpecFile#setMeasurementEnergyCalibration(EnergyCalibration, Measurement)}.
 *
 * <p>Instances are thread-safe; each method holds this object's lock while it
 * uses the native object.
 */
public final class EnergyCalibration implements AutoCloseable {

    static { Native.init(); }

    /** Underlying {@code SpecUtils_EnergyCal *}. Never 0 for a usable instance. */
    long rawHandle;

    /**
     * {@code SpecUtils_CountedRef_EnergyCal *}, or 0 if this wrapper
     * manages a raw EnergyCal. When non-zero, {@link #rawHandle} is a
     * non-owning pointer derived from this counted ref.
     */
    long countedRefHandle;

    private boolean ownsRaw;
    private boolean ownsCountedRef;

    // Re-registered whenever what this wrapper owns changes (see toCountedRef), so the safety-net
    // cleaner always frees exactly what the wrapper owns at the time it is collected.
    private Registration cleanerRegistration;

    // The Object the cleaner watches — once this wrapper becomes unreachable,
    // the cleaner fires. We capture handles into final locals so the lambda
    // doesn't re-read mutable fields after the owner is gone.
    private final Object cleanerOwner = new Object();

    /** Creates a new owned, uninitialized EnergyCalibration. */
    public EnergyCalibration() {
        this.rawHandle = Native.energyCalCreate();
        if (this.rawHandle == 0L) {
            throw new SpecUtilsException("energyCalCreate returned null");
        }
        this.countedRefHandle = 0L;
        this.ownsRaw = true;
        this.ownsCountedRef = false;
        this.cleanerRegistration = registerCleaner();
    }

    /** Internal: wraps an existing handle. */
    EnergyCalibration(long rawHandle, long countedRefHandle,
                      boolean ownsRaw, boolean ownsCountedRef) {
        this.rawHandle = rawHandle;
        this.countedRefHandle = countedRefHandle;
        this.ownsRaw = ownsRaw;
        this.ownsCountedRef = ownsCountedRef;
        this.cleanerRegistration = registerCleaner();
    }

    /**
     * Internal: wraps a counted reference this wrapper takes ownership of.
     * The reference is released if wrapping fails.
     */
    static EnergyCalibration fromCountedRef(long countedRefHandle) {
        final long rh;
        try {
            rh = Native.energyCalPtrFromRef(countedRefHandle);
        } catch (RuntimeException e) {
            Native.countedRefEnergyCalDestroy(countedRefHandle);
            throw e;
        }
        if (rh == 0L) {
            Native.countedRefEnergyCalDestroy(countedRefHandle);
            throw new SpecUtilsException("energyCalPtrFromRef returned null");
        }
        return new EnergyCalibration(rh, countedRefHandle, false, true);
    }

    private Registration registerCleaner() {
        final long rh = this.rawHandle;
        final long crh = this.countedRefHandle;
        final boolean oRaw = this.ownsRaw;
        final boolean oCounted = this.ownsCountedRef;
        return HandleCleaner.register(cleanerOwner, () -> {
            if (oCounted && crh != 0L) {
                Native.countedRefEnergyCalDestroy(crh);
            }
            if (oRaw && rh != 0L) {
                Native.energyCalDestroy(rh);
            }
        });
    }

    /**
     * Promotes a raw-owned EnergyCalibration to a counted-ref form (a
     * {@code std::shared_ptr}). After this call the wrapper manages a
     * counted ref; {@link #close()} decrements the shared_ptr, and the
     * calibration can no longer be modified.
     *
     * <p>Required before passing to {@link Measurement#setEnergyCalibration}.
     */
    public synchronized void toCountedRef() {
        throwIfClosed();
        if (countedRefHandle != 0L) {
            return; // already a counted ref
        }
        if (!ownsRaw) {
            throw new SpecUtilsException("toCountedRef requires owned raw EnergyCal");
        }
        final long crh = Native.energyCalMakeCountedRef(rawHandle);
        if (crh == 0L) {
            throw new SpecUtilsException("energyCalMakeCountedRef returned null");
        }
        // The counted ref now owns the raw EnergyCal: we keep rawHandle for read access, but no
        // longer own it, so the safety-net cleaner must release the counted ref instead.
        final Registration oldRegistration = cleanerRegistration;
        this.countedRefHandle = crh;
        this.ownsRaw = false;
        this.ownsCountedRef = true;
        // Re-derive the raw pointer from the ref — in the current C API it
        // is the same pointer, but this keeps the invariant explicit.
        this.rawHandle = Native.energyCalPtrFromRef(crh);
        this.cleanerRegistration = registerCleaner();
        oldRegistration.deregister();
    }

    public synchronized EnergyCalType type() {
        throwIfClosed();
        return NativeEnums.fromNative(EnergyCalType.class, Native.energyCalType(rawHandle));
    }

    public synchronized boolean valid() {
        throwIfClosed();
        return Native.energyCalValid(rawHandle);
    }

    public synchronized int numberCoefficients() {
        throwIfClosed();
        return Native.energyCalNumberCoefficients(rawHandle);
    }

    public synchronized float[] coefficients() {
        throwIfClosed();
        return Native.energyCalCoefficients(rawHandle);
    }

    public synchronized int numberDeviationPairs() {
        throwIfClosed();
        return Native.energyCalNumberDeviationPairs(rawHandle);
    }

    public synchronized float deviationEnergy(int pairIndex) {
        throwIfClosed();
        return Native.energyCalDeviationEnergy(rawHandle, pairIndex);
    }

    public synchronized float deviationOffset(int pairIndex) {
        throwIfClosed();
        return Native.energyCalDeviationOffset(rawHandle, pairIndex);
    }

    public synchronized int numberChannels() {
        throwIfClosed();
        return Native.energyCalNumberChannels(rawHandle);
    }

    /** @return the lower energy of each channel, plus the upper energy of the last channel; empty if unset. */
    public synchronized float[] channelEnergies() {
        throwIfClosed();
        return Native.energyCalChannelEnergies(rawHandle);
    }

    /**
     * @param devPairs flat array of [e0, off0, e1, off1, ...] (must have an
     *                 even length); may be null.
     */
    public synchronized void setPolynomial(int numChannels, float[] coeffs, float[] devPairs) {
        throwIfClosed();
        throwIfNotModifiable("setPolynomial");
        if (!Native.energyCalSetPolynomial(rawHandle, numChannels, coeffs, devPairs)) {
            throw new SpecUtilsException("energyCalSetPolynomial failed (invalid input)");
        }
    }

    /** @param devPairs see {@link #setPolynomial}. */
    public synchronized void setFullRangeFraction(int numChannels, float[] coeffs, float[] devPairs) {
        throwIfClosed();
        throwIfNotModifiable("setFullRangeFraction");
        if (!Native.energyCalSetFullRangeFraction(rawHandle, numChannels, coeffs, devPairs)) {
            throw new SpecUtilsException("energyCalSetFullRangeFraction failed");
        }
    }

    public synchronized void setLowerChannelEnergy(int numChannels, float[] channelEnergies) {
        throwIfClosed();
        throwIfNotModifiable("setLowerChannelEnergy");
        if (!Native.energyCalSetLowerChannelEnergy(rawHandle, numChannels, channelEnergies)) {
            throw new SpecUtilsException("energyCalSetLowerChannelEnergy failed");
        }
    }

    /** @throws SpecUtilsException if no calibration is set, or the energy is out of range. */
    public synchronized double channelForEnergy(double energy) {
        throwIfClosed();
        return Native.energyCalChannelForEnergy(rawHandle, energy);
    }

    /** @throws SpecUtilsException if no calibration is set, or the channel is out of range. */
    public synchronized double energyForChannel(double channel) {
        throwIfClosed();
        return Native.energyCalEnergyForChannel(rawHandle, channel);
    }

    /** @throws SpecUtilsException if no calibration is set. */
    public synchronized float lowerEnergy() {
        throwIfClosed();
        return Native.energyCalLowerEnergy(rawHandle);
    }

    /** @throws SpecUtilsException if no calibration is set. */
    public synchronized float upperEnergy() {
        throwIfClosed();
        return Native.energyCalUpperEnergy(rawHandle);
    }

    @Override
    public synchronized void close() {
        if (rawHandle == 0L && countedRefHandle == 0L) {
            return;
        }
        cleanerRegistration.deregister(); // don't double-free
        if (ownsCountedRef && countedRefHandle != 0L) {
            Native.countedRefEnergyCalDestroy(countedRefHandle);
        }
        if (ownsRaw && rawHandle != 0L) {
            Native.energyCalDestroy(rawHandle);
        }
        rawHandle = 0L;
        countedRefHandle = 0L;
        ownsRaw = false;
        ownsCountedRef = false;
    }

    /** Caller must hold this object's lock. */
    void throwIfClosed() {
        if (rawHandle == 0L) {
            throw new IllegalStateException("EnergyCalibration has been closed");
        }
    }

    private void throwIfNotModifiable(String what) {
        if (!ownsRaw) {
            throw new SpecUtilsException(what + " requires an owned raw EnergyCalibration"
                + " (a counted-ref calibration may be shared, so can not be modified)");
        }
    }
}
