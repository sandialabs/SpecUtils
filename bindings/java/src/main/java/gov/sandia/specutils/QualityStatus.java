package gov.sandia.specutils;

/**
 * Measurement self-reported quality.
 * Each constant corresponds, by name, to an enumerator of the C enum
 * {@code SpecUtils_QualityStatus} in {@code SpecUtils_c.h}; values are looked up from the native
 * library, so the order here does not need to match the C enum.
 */
public enum QualityStatus {
    Good,
    Suspect,
    Bad,
    Missing;

    public static QualityStatus fromOrdinal(int ordinal) {
        QualityStatus[] values = values();
        if (ordinal < 0 || ordinal >= values.length) {
            throw new IllegalArgumentException("QualityStatus ordinal out of range: " + ordinal);
        }
        return values[ordinal];
    }
}
