package gov.sandia.specutils;

import java.util.concurrent.ConcurrentHashMap;

import gov.sandia.specutils.internal.Native;

/**
 * Converts the public Java enums to and from the values of the corresponding
 * C enums in {@code SpecUtils_c.h}.
 *
 * <p>The Java {@code ordinal()} can not be used for this: some C enumerators
 * (e.g. {@code ParserType.Uri}, {@code SaveSpectrumAsType.HtmlD3}) only exist
 * when the native library is built with the matching option, which shifts the
 * values of the ones after them. So each constant is looked up by name in the
 * native library (once, then cached).
 */
final class NativeEnums {

    static { Native.init(); }

    private NativeEnums() { }

    private static final ConcurrentHashMap<Class<?>, int[]> VALUES = new ConcurrentHashMap<>();

    /**
     * @return the native value of {@code e}.
     * @throws SpecUtilsException if the native library was built without it.
     */
    static int toNative(Enum<?> e) {
        if (e == null) {
            throw new IllegalArgumentException("enum value is null");
        }
        final int value = values(e.getDeclaringClass())[e.ordinal()];
        if (value < 0) {
            throw new SpecUtilsException(e.getDeclaringClass().getSimpleName() + "." + e.name()
                + " is not supported by this build of the SpecUtils native library");
        }
        return value;
    }

    /**
     * @return the constant of {@code type} with native value {@code value}.
     * @throws IllegalArgumentException if there is no such constant.
     */
    static <E extends Enum<E>> E fromNative(Class<E> type, int value) {
        final int[] values = values(type);
        final E[] constants = type.getEnumConstants();
        for (int i = 0; i < values.length; i++) {
            if (values[i] == value) {
                return constants[i];
            }
        }
        throw new IllegalArgumentException(type.getSimpleName() + ": unknown native value " + value);
    }

    private static int[] values(Class<?> type) {
        int[] values = VALUES.get(type);
        if (values == null) {
            final Object[] constants = type.getEnumConstants();
            values = new int[constants.length];
            for (int i = 0; i < constants.length; i++) {
                values[i] = Native.enumNativeValue(type.getSimpleName(), ((Enum<?>) constants[i]).name());
            }
            VALUES.putIfAbsent(type, values);
        }
        return values;
    }
}
