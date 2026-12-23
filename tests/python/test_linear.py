import numpy as np
import pytest

import arraw


@pytest.fixture(scope="module")
def source(fixtures):
    return fixtures / "exif-32x24.dng"


def linear(path, state=None, **keywords):
    return arraw.develop(arraw.open(path), state, rendering=arraw.Rendering.LINEAR_CAMERA, **keywords)


def test_rendering_names():
    assert arraw.Rendering.DEVELOPED != arraw.Rendering.LINEAR_CAMERA
    assert arraw.ImageFileFormat.DNG.name == "DNG"


def test_linear_render_is_camera_native(source):
    image = linear(source)
    assert isinstance(image.encoding, arraw.CameraNative)
    assert image.size == arraw.ImageSize(32, 24)
    assert not isinstance(arraw.develop(arraw.open(source)).encoding, arraw.CameraNative)


def test_linear_dng_opens_again_with_the_same_camera(source, tmp_path):
    photo = arraw.open(source)
    target = tmp_path / "linear.dng"
    arraw.save(linear(source), target, bit_depth=16, metadata_from=photo)
    assert target.read_bytes()[:4] in (b"II*\x00", b"MM\x00*")

    again = arraw.load(target)
    assert isinstance(again.encoding, arraw.CameraNative)
    assert again.size == arraw.ImageSize(32, 24)
    # The colour matrix and the camera round trip are checked in the C++ D2 test.
    original = arraw.read_exif(source)
    assert original.make
    assert arraw.read_exif(target).make == original.make
    assert arraw.read_exif(target).model == original.model
    # It develops like any raw.
    assert arraw.develop(again).size == arraw.ImageSize(32, 24)


def test_dng_format_is_inferred_from_the_extension(source, tmp_path):
    arraw.save(linear(source), tmp_path / "a.dng", bit_depth=16)
    assert arraw.load(tmp_path / "a.dng").size == arraw.ImageSize(32, 24)


def test_dng_refuses_a_developed_image(source, tmp_path):
    with pytest.raises(ValueError):
        arraw.save(arraw.develop(arraw.open(source)), tmp_path / "x.dng", bit_depth=16)
    assert not (tmp_path / "x.dng").exists()


def test_linear_render_of_a_non_raw_is_value_error(source, tmp_path):
    card = tmp_path / "card.png"
    arraw.save(arraw.develop(arraw.open(source)), card)
    with pytest.raises(ValueError):
        arraw.develop(arraw.load(card), rendering=arraw.Rendering.LINEAR_CAMERA)


def test_float_tiff_keeps_values_above_one(source, tmp_path):
    bright = linear(source, arraw.open(source).with_(exposure=2.0).state, size=16)
    target = tmp_path / "f.tif"
    arraw.save(bright, target, bit_depth=32)
    back = arraw.load(target)
    assert back.size == arraw.ImageSize(16, 12)
    assert back.pixels.dtype == np.float32
    assert back.pixels.max() > 1.0

    narrow = tmp_path / "s.tif"
    arraw.save(bright, narrow, bit_depth=16)
    clipped = arraw.load(narrow).pixels
    assert clipped.max() <= 1.0 if clipped.dtype.kind == "f" else clipped.max() == 65535


def test_camera_native_save_needs_an_explicit_bit_depth(source, tmp_path):
    for name in ("x.dng", "x.tif"):
        with pytest.raises(ValueError):
            arraw.save(linear(source), tmp_path / name)
        assert not (tmp_path / name).exists()


@pytest.mark.parametrize(
    "name, keywords",
    [
        ("x.jpg", {"bit_depth": 16}),
        ("x.png", {"bit_depth": 16}),
        ("x.tif", {"bit_depth": 16, "sharpening": 20}),
        ("x.dng", {"bit_depth": 32}),
    ],
)
def test_camera_native_save_refuses_what_it_cannot_write(source, tmp_path, name, keywords):
    with pytest.raises(ValueError):
        arraw.save(linear(source), tmp_path / name, **keywords)
    assert not (tmp_path / name).exists()


def test_export_settings_linear_fields():
    settings = arraw.ExportSettings(format=arraw.ImageFileFormat.TIFF, linear=True,
                                    float_samples=True)
    assert settings.linear and settings.float_samples
    settings.validate()
    assert not arraw.ExportSettings().linear
    assert not arraw.ExportSettings().float_samples
    with pytest.raises(ValueError):
        arraw.ExportSettings(format=arraw.ImageFileFormat.JPEG, float_samples=True).validate()
    dng = arraw.ExportSettings(format=arraw.ImageFileFormat.DNG, sharpening=20).canonical()
    assert dng.linear and not dng.float_samples and dng.sharpening == 0


def test_inconsistent_linear_settings_are_refused():
    for settings in (
        arraw.ExportSettings(format=arraw.ImageFileFormat.DNG, float_samples=True),
        arraw.ExportSettings(format=arraw.ImageFileFormat.DNG, linear=False),
        arraw.ExportSettings(format=arraw.ImageFileFormat.JPEG, linear=True),
    ):
        with pytest.raises(ValueError):
            settings.validate()
