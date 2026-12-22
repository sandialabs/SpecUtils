package gov.sandia.specutils;

/**
 * What the Measurement represents (background, foreground, calibration
 * source, etc.).
 * Each constant corresponds, by name, to an enumerator of the C enum
 * {@code SpecUtils_SourceType} in {@code SpecUtils_c.h}; values are looked up from the native
 * library, so the order here does not need to match the C enum.
 */
public enum SourceType {
    IntrinsicActivity,
    Calibration,
    Background,
    Foreground,
    Unknown;

    public static SourceType fromOrdinal(int ordinal) {
        SourceType[] values = values();
        if (ordinal < 0 || ordinal >= values.length) {
            throw new IllegalArgumentException("SourceType ordinal out of range: " + ordinal);
        }
        return values[ordinal];
    }
}
