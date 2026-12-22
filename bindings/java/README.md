# SpecUtils Java Bindings (hand-written JNI)

Java wrapper for the [SpecUtils](https://github.com/sandialabs/SpecUtils)
gamma spectrum file library. Unlike the SWIG-based binding in
[`../swig`](../swig/), this binding is hand-written: a small JNI glue layer
on top of the existing C binding layer, with idiomatic Java wrapper classes
on top of that.

Why two Java bindings? The SWIG binding has been historically fragile on
Windows when the Java runtime used at build time differs from the one used
at runtime — a hazard of SWIG's generated JNI code. This binding keeps the
native/Java boundary tiny and well-understood, which is much more robust to
Java version changes.

## Architecture

- **Layer 0** — existing C++ SpecUtils library
- **Layer 1** — existing C bindings (`bindings/c/SpecUtils_c.h`)
- **Layer 2** — `SpecUtilsJava` native shared library: thin JNI glue
  (`src/main/cpp/SpecUtilsJni.cpp`) translating between Java and the C API
- **Layer 3** — Java wrapper classes (`src/main/java/gov/sandia/specutils/`):
  `SpecFile`, `Measurement`, `EnergyCalibration`, enums,
  `SpecUtilsException`

## Runtime requirements

- **Java 8 or newer** at runtime. The `SpecUtils.jar` is compiled with
  `javac --release 8`.
- The native library `libSpecUtilsJava.{so,jnilib}` / `SpecUtilsJava.dll`
  must be on the JVM's `java.library.path`, or its location must be given
  via `-Dspecutils.nativeLibrary=/path/to/library`.

## Build

Requires CMake 3.14+ and a JDK 11 or newer (build-time only — runtime is
still Java 8+). JDK 11+ is required because we use `javac -h` to emit JNI
headers from the Java `native` method declarations.

```bash
cmake -S bindings/java -B build \
    -DSpecUtils_FLT_PARSE_METHOD=FastFloat -DSpecUtils_FETCH_FAST_FLOAT=ON \
    -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

Produces, in `build/`:
- `SpecUtils.jar`
- `libSpecUtilsJava.so` / `libSpecUtilsJava.jnilib` / `SpecUtilsJava.dll`

## Usage example

```java
import gov.sandia.specutils.SpecFile;
import gov.sandia.specutils.Measurement;
import gov.sandia.specutils.SaveSpectrumAsType;

try (SpecFile sf = new SpecFile()) {
    sf.loadFile("detector.n42");
    System.out.println("Measurements: " + sf.numberMeasurements());
    System.out.println("Manufacturer: " + sf.manufacturer());

    for (int i = 0; i < sf.numberMeasurements(); i++) {
        try (Measurement m = sf.measurement(i)) {  // reference counted
            System.out.printf("  [%d] live=%.2fs counts=%.0f%n",
                i, m.liveTime(), m.gammaCountSum());
        }
    }

    sf.writeToFile("detector.pcf", SaveSpectrumAsType.Pcf);
}
```

## Resource management

`SpecFile`, `Measurement`, and `EnergyCalibration` all implement
`AutoCloseable`. Use them inside try-with-resources to release the
underlying C++ memory promptly. A background daemon thread (backed by
`PhantomReference`, see `internal/HandleCleaner.java`) is also a safety net
for users who forget to close — but explicit `close()` is strongly preferred.

Measurements returned by `SpecFile.measurement(...)` are *file-backed*: each
wrapper holds its own reference to the measurement, so it stays valid even
after the `SpecFile` is modified or closed, and `close()` releases that
reference. The `SpecFile` keeps bookkeeping about its measurements (sample
numbers, detector names, sums, ...), so when possible change them through the
`SpecFile.setMeasurement...(..., m)` methods; if you use the `Measurement`'s own
setters, call `SpecFile.cleanup(...)` when you are done making changes.

Measurements you create yourself with `new Measurement()`, `clone_()` or
`SpecFile.sumMeasurements(...)` are *owned* and can be modified freely;
`close()` (or letting the GC see them unreachable) frees them.
`SpecFile.addMeasurement(m, ...)` transfers ownership of an owned `m` to the
`SpecFile`; afterwards `m` is a file-backed handle to the added
measurement, and should still be closed. A file-backed measurement can not be
added to a file (add a `clone_()` of it instead).

`Measurement.energyCalibration()` returns an `EnergyCalibration` holding its
own reference to the (shared, unmodifiable) calibration, so it also stays valid
after the measurement changes calibration or is closed. To give a measurement
a new calibration, create an `EnergyCalibration`, set it up, call
`toCountedRef()`, then pass it to `Measurement.setEnergyCalibration(...)` or
`SpecFile.setMeasurementEnergyCalibration(...)`.

The wrapper classes are thread-safe: every method holds the object's lock
while it uses the native object, so a concurrent `close()` waits for calls in
progress (and later calls throw `IllegalStateException`).

## Errors and text encoding

Errors from the native library are thrown as `SpecUtilsException`; no C++
exception can escape into the JVM. Strings are passed to and from native code
as standard UTF-8. Text in spectrum files that is not valid UTF-8 (often
Latin-1 / Windows-1252, e.g. a `0xB0` degree sign) has each invalid byte
decoded as the Latin-1 character with that value.

Enum constants are mapped to the native library's enum values by name, so
`ParserType.Uri`, `SaveSpectrumAsType.HtmlD3`, etc. only work if the native
library was built with the corresponding option; otherwise using them throws
`SpecUtilsException`.

## Comparison with the SWIG binding

| Feature              | SWIG (`../swig`)             | JNI (this)                      |
|----------------------|------------------------------|---------------------------------|
| Generated or hand    | Generated by SWIG            | Hand-written                    |
| Native library name  | `SpecUtilsJni`               | `SpecUtilsJava`                 |
| Package              | `gov.sandia.specutils`       | `gov.sandia.specutils` (same)   |
| Method naming        | snake_case (C-like)          | camelCase (Java idiom)          |
| Error model          | Boolean return values        | Exceptions (`SpecUtilsException`) |
| Collections          | `FloatVector` / `StringVector` wrappers | Java `float[]` / `String[]`    |
| Cleanup              | Finalizer via SWIG           | `AutoCloseable` + PhantomReference |
| Windows fragility    | Version-sensitive            | Minimal glue, robust            |

Because both bindings use the same `gov.sandia.specutils` package, they
**cannot** be used together on a single classpath — pick one.

## CI artifacts

Pre-built `jni_java_*` artifacts are produced by the
`.github/workflows/java_jni.yml` workflow and attached to the
`bleeding-edge` release.
