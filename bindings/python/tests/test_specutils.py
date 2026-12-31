import unittest
import SpecUtils
from datetime import datetime

import io
import os
import errno
import tempfile
from pathlib import Path


class TestSpecUtilsBasic(unittest.TestCase):
    def setUp(self):
        self.spec = SpecUtils.SpecFile()

    def test_load_file(self):
        script_dir = Path(__file__).parent.resolve()
        file_path = os.path.join(script_dir, "..", "examples", "passthrough.n42")
        self.spec.loadFile(file_path, SpecUtils.ParserType.Auto)
        self.assertTrue(self.spec.numMeasurements() > 0)

    def test_load_file_from_stream_auto(self):
        script_dir = Path(__file__).parent.resolve()
        file_path = os.path.join(script_dir, "..", "examples", "passthrough.n42")

        with open(file_path, "rb") as f:
            data = f.read()

        buf = io.BytesIO(data)
        spec1 = SpecUtils.SpecFile()
        spec1.loadFileFromStream(buf, "passthrough.n42")
        self.assertTrue(spec1.numMeasurements() > 0)

        with open(file_path, "rb") as f:
            spec2 = SpecUtils.SpecFile()
            spec2.loadFileFromStream(f, "passthrough.n42")
            self.assertTrue(spec2.numMeasurements() > 0)

        class NonSeekable:
            def __init__(self, b):
                self._b = b
                self._i = 0
            def read(self, n=-1):
                if n is None or n < 0:
                    n = len(self._b) - self._i
                out = self._b[self._i:self._i+n]
                self._i += len(out)
                return out

        with self.assertRaises(RuntimeError):
            SpecUtils.SpecFile().loadFileFromStream(NonSeekable(data), "passthrough.n42")

    def test_stream_auto_parser_fallback(self):
        # With no usable file extension, loadFileFromStream tries each parser in turn on the same
        #  stream; formats tried after PCF used to fail (the PCF parser left stream exceptions
        #  enabled), and TXT made the ASCII SPC parser take quadratic time.
        script_dir = Path(__file__).parent.resolve()
        file_path = os.path.join(script_dir, "..", "examples", "passthrough.n42")
        orig = SpecUtils.SpecFile()
        orig.loadFile(file_path, SpecUtils.ParserType.Auto)
        samples = sorted(orig.sampleNumbers())[:2]

        for fmt in ("SpeIaea", "Asc", "Txt", "Csv", "Pcf", "N42_2012"):
            out = io.BytesIO()
            orig.writeToStream(out, samples, orig.detectorNames(), getattr(SpecUtils.SaveSpectrumAsType, fmt))
            for name in ("noextension", "spectrum.bin"):
                with self.subTest(format=fmt, name=name):
                    spec = SpecUtils.SpecFile()
                    spec.loadFileFromStream(io.BytesIO(out.getvalue()), name)
                    self.assertGreater(spec.numMeasurements(), 0)

    def test_load_save_file(self):
        script_dir = Path(__file__).parent.resolve()
        file_path = os.path.join(script_dir, "..", "examples", "passthrough.n42")

        orig = SpecUtils.SpecFile()
        orig.loadFile(file_path, SpecUtils.ParserType.Auto)
        self.assertTrue(orig.numMeasurements() > 0)

        with tempfile.TemporaryDirectory() as temp_dir:
            pcf_path = os.path.join(temp_dir, "passthrough_saved.pcf")
            with open(pcf_path, "wb") as pcffile:
                orig.writeToStream(
                    pcffile,
                    orig.sampleNumbers(),
                    orig.detectorNames(),
                    SpecUtils.SaveSpectrumAsType.Pcf,
                )

            pcfreread = SpecUtils.SpecFile()
            pcfreread.loadFile(pcf_path, SpecUtils.ParserType.Pcf)
            self.assertEqual(pcfreread.numMeasurements(), orig.numMeasurements())

            with open(pcf_path, "rb") as pcfinfile:
                pcfreread2 = SpecUtils.SpecFile()
                pcfreread2.loadFromPcf(pcfinfile)
                self.assertEqual(pcfreread2.numMeasurements(), orig.numMeasurements())

            n42_path = os.path.join(temp_dir, "passthrough_saved.n42")
            with open(n42_path, "wb") as n42outfile:
                orig.writeToStream(
                    n42outfile,
                    orig.sampleNumbers(),
                    orig.detectorNames(),
                    SpecUtils.SaveSpectrumAsType.N42_2012,
                )

            with open(n42_path, "rb") as n42infile:
                n42reread = SpecUtils.SpecFile()
                n42reread.loadFromN42(n42infile)
                self.assertEqual(n42reread.numMeasurements(), orig.numMeasurements())

    def test_create_measurement(self):
        # Create and configure a new measurement
        meas = SpecUtils.Measurement()
        
        # Test setting basic properties
        new_live_time = 10
        new_real_time = 15
        new_gamma_counts = [0, 1.1, 2, 3, 4, 5.9, 6, 7, 8, 9, 8, 7, 6, 5, 4, 3, 2, 1]
        meas.setGammaCounts(new_gamma_counts, new_live_time, new_real_time)
    
        # Assert the values were set correctly
        self.assertEqual( meas.liveTime(), new_live_time )
        self.assertEqual( meas.realTime(), new_real_time )
        self.assertEqual( len(list(meas.gammaCounts())), len(new_gamma_counts) )
        # We cant directly compare the arrays, since the original numbers are doubles
        # and SpecUtils uses floats in Python
        for i in range(len(new_gamma_counts)):
            self.assertAlmostEqual(list(meas.gammaCounts())[i], new_gamma_counts[i], places=5)

    def test_energy_calibration(self):
        meas = SpecUtils.Measurement()
        
        # Set up energy calibration
        energy_cal_coefficients = [0, 3000]
        deviation_pairs = [(100, -10), (1460, 15), (3000, 0)]
        new_gamma_counts = [0, 1.1, 2, 3, 4, 5.9, 6, 7, 8, 9, 8, 7, 6, 5, 4, 3, 2, 1]
        num_channels = len(new_gamma_counts)
        new_live_time = 10
        new_real_time = 15
        new_gamma_counts = [0, 1.1, 2, 3, 4, 5.9, 6, 7, 8, 9, 8, 7, 6, 5, 4, 3, 2, 1]
        meas.setGammaCounts(new_gamma_counts, new_live_time, new_real_time)
    

        energy_cal = SpecUtils.EnergyCalibration.fromFullRangeFraction(
            num_channels, 
            energy_cal_coefficients, 
            deviation_pairs
        )
        
        meas.setEnergyCalibration(energy_cal)
        
        # Test channel to energy conversion
        test_channel = 9  # middle channel
        lower_energy = meas.gammaChannelLower(test_channel)
        upper_energy = meas.gammaChannelUpper(test_channel)
        self.assertLess(lower_energy, upper_energy)

    def test_file_operations(self):
        info = SpecUtils.SpecFile()
        
        # Test file loading
        with self.assertRaises(RuntimeError):
            # Should raise error for non-existent file
            info.loadFile("nonexistent_file.n42", SpecUtils.ParserType.Auto)

    def test_measurement_metadata(self):
        meas = SpecUtils.Measurement()
        
        # Test setting metadata
        test_title = "Test Measurement"
        test_time = datetime.fromisoformat('2022-08-26T00:05:23')
        test_remarks = ['Test Remark 1', 'Test Remark 2']
        
        meas.setTitle(test_title)
        meas.setStartTime(test_time)
        meas.setRemarks(test_remarks)
        meas.setSourceType(SpecUtils.SourceType.Foreground)
        
        # Verify metadata
        self.assertEqual( meas.title(), test_title )
        self.assertEqual( meas.startTime(), test_time )
        self.assertEqual( meas.remarks(), test_remarks )
        self.assertEqual( meas.sourceType(), SpecUtils.SourceType.Foreground )

    def test_position_setting(self):
        meas = SpecUtils.Measurement()
        
        test_lat = 37.6762183189832
        test_lon = -121.70622613299014
        test_time = datetime.fromisoformat('2022-08-26T00:05:23')
        
        meas.setPosition(
            Latitude=test_lat,
            Longitude=test_lon,
            PositionTime=test_time
        )
        
        self.assertEqual( meas.latitude(), test_lat )
        self.assertEqual( meas.longitude(), test_lon )
        self.assertEqual( meas.positionTime(), test_time )


def example_path():
    return os.path.join(Path(__file__).parent.resolve(), "..", "examples", "passthrough.n42")


def load_example():
    spec = SpecUtils.SpecFile()
    spec.loadFile(example_path(), SpecUtils.ParserType.Auto)
    return spec


def small_spec_file(num_channels=16):
    meas = SpecUtils.Measurement()
    meas.setGammaCounts([float(i) for i in range(num_channels)], 10.0, 11.0)
    spec = SpecUtils.SpecFile()
    spec.addMeasurement(meas, True)
    return spec


class GreedyStream:
    """A duck-typed seekable stream whose read(n) ignores n and returns everything left."""
    def __init__(self, data):
        self._data = data
        self._pos = 0

    def read(self, n=-1):
        out = self._data[self._pos:]
        self._pos = len(self._data)
        return out

    def seek(self, offset, whence=0):
        base = {0: 0, 1: self._pos, 2: len(self._data)}[whence]
        self._pos = max(0, min(len(self._data), base + offset))
        return self._pos

    def tell(self):
        return self._pos


class FailingWriter:
    """An output stream whose write() always fails, like a file on a full disk."""
    def __init__(self):
        self.calls = 0

    def write(self, data):
        self.calls += 1
        raise OSError(errno.ENOSPC, "No space left on device")

    def flush(self):
        pass


class TestBindingRegressions(unittest.TestCase):
    def test_read_returning_more_than_requested(self):
        # Used to copy everything read() returned into a fixed 4096 byte buffer (heap overflow).
        with open(example_path(), "rb") as f:
            data = f.read()
        self.assertGreater(len(data), 4096)
        orig = load_example()

        spec = SpecUtils.SpecFile()
        spec.setInfoFromN42File(GreedyStream(data))
        self.assertEqual(spec.numMeasurements(), orig.numMeasurements())
        self.assertAlmostEqual(spec.gammaCountSum(), orig.gammaCountSum(), delta=1e-6 * orig.gammaCountSum())

        spec = SpecUtils.SpecFile()
        spec.loadFileFromStream(GreedyStream(data), "passthrough.n42")
        self.assertEqual(spec.numMeasurements(), orig.numMeasurements())

    def test_non_stream_input_raises(self):
        with self.assertRaises(RuntimeError):
            SpecUtils.SpecFile().loadFromN42(example_path())  # a path, not a stream

    def test_negative_sample_numbers(self):
        # Used to be returned as 2**64 - 1.
        meas = SpecUtils.Measurement()
        meas.setGammaCounts([1.0] * 16, 1.0, 1.0)
        meas.setSampleNumber(-1)
        spec = SpecUtils.SpecFile()
        spec.addMeasurement(meas, False)
        spec.cleanupAfterLoad(DontChangeOrReorderSamples=True, RebinToCommonBinning=False,
                              ReorderSamplesByTime=False)
        self.assertEqual(spec.sampleNumbers(), [-1])
        self.assertTrue(all(isinstance(n, int) for n in spec.detectorNumbers()))

        # The returned sample numbers must be usable as input again
        summed = spec.sumMeasurements(spec.sampleNumbers(), spec.detectorNames())
        self.assertAlmostEqual(summed.gammaCountSum(), 16.0)

    def test_stl_container_arguments_and_returns(self):
        # Used to raise TypeError, as the nanobind std::vector/std::pair casters were not included.
        cal = SpecUtils.EnergyCalibration()
        cal.setPolynomial(16, [0.0, 3.0], [(0.0, 0.0), (100.0, 5.0)])
        self.assertEqual(cal.type(), SpecUtils.EnergyCalType.Polynomial)
        self.assertEqual(cal.numChannels(), 16)
        self.assertEqual(cal.deviationPairs(), [(0.0, 0.0), (100.0, 5.0)])

        cal.setFullRangeFraction(16, [0.0, 48.0], [])
        self.assertEqual(cal.type(), SpecUtils.EnergyCalType.FullRangeFraction)
        self.assertEqual(cal.deviationPairs(), [])

        energies = [0.0, 1.0, 2.0, 3.0, 4.0]
        cal.setLowerChannelEnergy(4, energies)
        self.assertEqual(cal.type(), SpecUtils.EnergyCalType.LowerChannelEdge)
        self.assertEqual(cal.channelEnergies(), energies)

        cal2 = SpecUtils.EnergyCalibration.fromLowerChannelEnergies(4, energies)
        self.assertEqual(cal2.numChannels(), 4)
        self.assertEqual(cal2.channelEnergies(), energies)

        meas = SpecUtils.Measurement()
        meas.setGammaCounts([1.0] * 16, 1.0, 1.0)
        meas.setNeutronCounts([3.0, 4.0], 1.0)
        self.assertEqual(meas.neutronCounts(), [3.0, 4.0])
        meas.setEnergyCalibration(
            SpecUtils.EnergyCalibration.fromPolynomial(16, [0.0, 3.0], [(0.0, 0.0), (100.0, 5.0)]))
        self.assertEqual(meas.deviationPairs(), [(0.0, 0.0), (100.0, 5.0)])

    def test_deviation_pair_validation(self):
        # A one-element tuple used to be indexed out of bounds (segfault).
        with self.assertRaises(ValueError):
            SpecUtils.EnergyCalibration.fromPolynomial(16, [0.0, 3.0], [(1.0,)])
        with self.assertRaises(ValueError):
            SpecUtils.EnergyCalibration.fromFullRangeFraction(16, [0.0, 48.0], [(1.0, 2.0, 3.0)])

        # Any two-element sequence is accepted
        cal = SpecUtils.EnergyCalibration.fromPolynomial(16, [0.0, 3.0], [[0.0, 0.0], (100.0, 5.0)])
        self.assertEqual(cal.deviationPairs(), [(0.0, 0.0), (100.0, 5.0)])

    def test_set_energy_calibration_copies(self):
        # Changing the calibration afterwards must not change the Measurement (which could
        #  otherwise end up with fewer channel energies than channels).
        meas = SpecUtils.Measurement()
        meas.setGammaCounts([1.0] * 16, 1.0, 1.0)
        cal = SpecUtils.EnergyCalibration.fromPolynomial(16, [0.0, 3.0])
        meas.setEnergyCalibration(cal)
        cal.setPolynomial(8, [0.0, 1.0], [])
        self.assertEqual(len(meas.channelEnergies()), 17)
        self.assertAlmostEqual(meas.gammaChannelUpper(15), 48.0, places=3)

    def test_set_neutron_counts_keywords(self):
        # The LiveTime keyword used to be merged with the docstring by a missing comma.
        spec = small_spec_file()
        spec.setNeutronCounts(ContainedNeutrons=True, Counts=5.0, Measurement=spec.measurement(0), LiveTime=2.0)
        self.assertTrue(spec.measurement(0).containedNeutron())
        self.assertAlmostEqual(spec.measurement(0).neutronCountsSum(), 5.0)

    def test_write_errors_propagate(self):
        # Output smaller than the 4096 byte buffer only reaches Python at the end, which used to be
        #  done from a destructor that swallowed the error, so the call reported success.
        small = small_spec_file()
        for name in ("writeCsv", "writeTxt", "writePcf", "write2006N42", "write2012N42Xml"):
            with self.subTest(writer=name):
                writer = FailingWriter()
                with self.assertRaises(OSError):
                    getattr(small, name)(writer)
                self.assertEqual(writer.calls, 1)  # nothing more is attempted after an error

        big = load_example()
        with self.assertRaises(OSError):
            big.writeToStream(FailingWriter(), big.sampleNumbers(), big.detectorNames(),
                              SpecUtils.SaveSpectrumAsType.N42_2012)

        # An error on the very last write must be reported too.
        #  The output is only counted, and not kept, since it is about 190 MB, which can be more than
        #  32-bit versions of Python can handle.
        class CountingWriter:
            def __init__(self, fail_from=None):
                self.size = 0
                self.fail_from = fail_from
            def write(self, data):
                if self.fail_from is not None and self.size + len(data) >= self.fail_from:
                    raise OSError(errno.ENOSPC, "No space left on device")
                self.size += len(data)
                return len(data)
            def flush(self):
                pass

        full = CountingWriter()
        big.writeCsv(full)
        self.assertGreater(full.size, 4096)
        fail_last = CountingWriter(full.size)
        with self.assertRaises(OSError):
            big.writeCsv(fail_last)
        self.assertGreaterEqual(fail_last.size, full.size - 4096)  # i.e., only the last write failed

    def test_text_streams(self):
        # A multi-byte UTF-8 character split between two 4096 byte chunks used to fail to decode,
        #  silently truncating the output.
        spec = small_spec_file()
        remark = "x" + "\u00b5" * 5000
        spec.setRemarks([remark])
        out = io.StringIO()
        spec.write2012N42Xml(out)
        self.assertIn(remark, out.getvalue())

        # Binary formats can not be written to a text stream
        with self.assertRaises(RuntimeError):
            spec.writePcf(io.StringIO())

    @unittest.skipUnless(hasattr(SpecUtils.SaveSpectrumAsType, "Uri"), "URI spectra not enabled")
    def test_stream_parsers_seeking_to_a_position(self):
        # The URI (and JSON, LZS, RadiaCode, ...) parsers return to a saved std::streampos, which used
        #  to fail for Python streams, so they could not be loaded from a stream.
        spec = small_spec_file()
        out = io.BytesIO()
        spec.writeToStream(out, spec.sampleNumbers(), spec.detectorNames(), SpecUtils.SaveSpectrumAsType.Uri)

        reread = SpecUtils.SpecFile()
        self.assertTrue(reread.loadFromUri(io.BytesIO(out.getvalue())))
        self.assertEqual(reread.numMeasurements(), 1)

        reread = SpecUtils.SpecFile()
        reread.loadFileFromStream(io.BytesIO(out.getvalue()), "spectrum.uri")
        self.assertEqual(reread.numMeasurements(), 1)

    def test_write_integer_chn_detector_numbers(self):
        # Detector numbers (as documented) used to raise an exception; only names worked.
        spec = load_example()
        sample = [sorted(spec.sampleNumbers())[0]]
        by_num, by_name = io.BytesIO(), io.BytesIO()
        spec.writeIntegerChn(by_num, sample, [spec.detectorNumbers()[0]])
        spec.writeIntegerChn(by_name, sample, [spec.detectorNames()[0]])
        self.assertGreater(len(by_num.getvalue()), 0)
        self.assertEqual(by_num.getvalue(), by_name.getvalue())

    @unittest.skipUnless(hasattr(SpecUtils, "write_d3_html"), "D3 charts not enabled")
    def test_d3_html_entries_are_validated(self):
        # A one-element tuple used to be indexed out of bounds (segfault).
        spec = small_spec_file()
        with self.assertRaises(ValueError):
            SpecUtils.write_d3_html(io.BytesIO(), [(spec.measurement(0),)], SpecUtils.D3SpectrumChartOptions())

        out = io.BytesIO()
        self.assertTrue(SpecUtils.write_d3_html(out, [(spec.measurement(0), SpecUtils.D3SpectrumOptions())],
                                                SpecUtils.D3SpectrumChartOptions()))
        self.assertGreater(len(out.getvalue()), 0)


if __name__ == '__main__':
    unittest.main()
