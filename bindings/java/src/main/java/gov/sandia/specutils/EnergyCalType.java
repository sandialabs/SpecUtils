package gov.sandia.specutils;

/**
 * Form of the channel-to-energy mapping for an EnergyCalibration.
 * Each constant corresponds, by name, to an enumerator of the C enum
 * {@code SpecUtils_EnergyCalType} in {@code SpecUtils_c.h}; values are looked up from the native
 * library, so the order here does not need to match the C enum.
 */
public enum EnergyCalType {
    Polynomial,
    FullRangeFraction,
    LowerChannelEdge,
    UnspecifiedUsingDefaultPolynomial,
    InvalidEquationType;

    public static EnergyCalType fromOrdinal(int ordinal) {
        EnergyCalType[] values = values();
        if (ordinal < 0 || ordinal >= values.length) {
            throw new IllegalArgumentException("EnergyCalType ordinal out of range: " + ordinal);
        }
        return values[ordinal];
    }
}
