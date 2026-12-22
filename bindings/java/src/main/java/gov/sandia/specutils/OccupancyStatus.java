package gov.sandia.specutils;

/**
 * Portal-monitor occupancy state for a Measurement.
 * Each constant corresponds, by name, to an enumerator of the C enum
 * {@code SpecUtils_OccupancyStatus} in {@code SpecUtils_c.h}; values are looked up from the native
 * library, so the order here does not need to match the C enum.
 */
public enum OccupancyStatus {
    NotOccupied,
    Occupied,
    Unknown;

    public static OccupancyStatus fromOrdinal(int ordinal) {
        OccupancyStatus[] values = values();
        if (ordinal < 0 || ordinal >= values.length) {
            throw new IllegalArgumentException("OccupancyStatus ordinal out of range: " + ordinal);
        }
        return values[ordinal];
    }
}
