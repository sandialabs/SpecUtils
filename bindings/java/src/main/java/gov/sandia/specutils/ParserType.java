package gov.sandia.specutils;

/**
 * Input spectrum-file format to parse. Each constant corresponds, by name, to
 * an enumerator of the C enum {@code SpecUtils_ParserType} in
 * {@code bindings/c/SpecUtils_c.h}; the values are looked up from the native
 * library, so the order here does not need to match the C enum.
 *
 * <p>Note: {@code Uri} is only available when SpecUtils was built with
 * {@code SpecUtils_ENABLE_URI_SPECTRA=ON}. Using it against a library built
 * without URI support will throw {@link SpecUtilsException}.
 */
public enum ParserType {
    N42_2006,
    N42_2012,
    Spc,
    Exploranium,
    Pcf,
    Chn,
    SpeIaea,
    TxtOrCsv,
    Cnf,
    TracsMps,
    Aram,
    SPMDailyFile,
    AmptekMca,
    MicroRaider,
    RadiaCode,
    SpectraLine,
    OrtecListMode,
    Tka,
    MultiAct,
    Phd,
    Lzs,
    ScanDataXml,
    Json,
    CaenHexagonGXml,
    AspectSpc,
    Asc,
    Uri,
    Mpa,
    Root,
    Auto;

    public static ParserType fromOrdinal(int ordinal) {
        ParserType[] values = values();
        if (ordinal < 0 || ordinal >= values.length) {
            throw new IllegalArgumentException("ParserType ordinal out of range: " + ordinal);
        }
        return values[ordinal];
    }
}
