import pytest

import arraw


def test_defaults_match_cpp_defaults():
    s = arraw.DevelopSettings()
    assert s.color.white_balance == arraw.WhiteBalanceMode.AS_SHOT
    assert s.color.temperature is None
    assert s.color.tint is None
    t = s.tone
    assert (t.exposure, t.contrast, t.shadows, t.highlights, t.blacks, t.whites) == (0,) * 6
    assert t.filmic_highlights == 25.0
    assert t.base_look == "linear"
    g = s.geometry
    assert g.rotation == arraw.QuarterTurn.NONE
    assert not g.flip_horizontal and not g.flip_vertical
    assert g.straighten == 0.0
    assert g.crop.rectangle is None
    assert g.crop.aspect == arraw.FreeCropAspect()


def test_colour_defaults():
    s = arraw.DevelopSettings()
    assert (s.color.saturation, s.color.vibrance) == (0.0, 0.0)
    for band in ("red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"):
        assert getattr(s.hsl, band) == arraw.HueBand()
        assert getattr(s.black_and_white, band) == 0.0
    assert (s.hsl.red.hue, s.hsl.red.saturation, s.hsl.red.luminance) == (0.0, 0.0, 0.0)
    assert s.black_and_white.convert_to_grayscale is False


def test_nested_defaults_equal_default_settings():
    assert arraw.DevelopSettings() == arraw.DevelopSettings(
        color=arraw.ColorSettings(),
        geometry=arraw.GeometrySettings(),
        tone=arraw.ToneSettings(),
        hsl=arraw.HslSettings(),
        black_and_white=arraw.BlackAndWhiteSettings(),
    )


def test_colour_settings_construct_and_round_trip_json():
    settings = arraw.DevelopSettings(
        color=arraw.ColorSettings(saturation=-20.0, vibrance=35.5),
        hsl=arraw.HslSettings(
            red=arraw.HueBand(hue=10.0, saturation=-5.0, luminance=2.5),
            magenta=arraw.HueBand(luminance=-40.0),
        ),
        black_and_white=arraw.BlackAndWhiteSettings(convert_to_grayscale=True, red=60.0, blue=-30.0),
    )
    assert settings.color.vibrance == 35.5
    assert settings.hsl.red.hue == 10.0
    assert settings.hsl.magenta.luminance == -40.0
    assert settings.black_and_white.convert_to_grayscale
    assert arraw.DevelopSettings.from_json(settings.to_json()) == settings
    assert arraw.DevelopSettings() != settings


def test_flat_keywords_reach_the_colour_leaves():
    settings = arraw.DevelopSettings().with_(
        saturation=15.0, hue_red=20.0, luminance_aqua=-30.0, convert_to_grayscale=True, gray_blue=45.0
    )
    assert settings.color.saturation == 15.0
    assert settings.hsl.red.hue == 20.0
    assert settings.hsl.aqua.luminance == -30.0
    assert settings.black_and_white.convert_to_grayscale
    assert settings.black_and_white.blue == 45.0


def test_curve_defaults_are_identities():
    curves = arraw.DevelopSettings().tone_curve
    assert curves == arraw.ToneCurveSettings()
    for curve in (curves.luma, curves.red, curves.green, curves.blue):
        assert curve == arraw.ToneCurve()
        assert curve.points == [(0.0, 0.0), (1.0, 1.0)]
        assert curve.is_identity


def test_curve_points_are_tuples_that_keep_their_spelling():
    curve = arraw.ToneCurve([[0, 0], (0.3, 0.7), (1.0, 1)])
    assert curve.points == [(0.0, 0.0), (0.3, 0.7), (1.0, 1.0)]
    assert not curve.is_identity
    assert arraw.ToneCurve([(0, 0), (1, 1)]).is_identity
    assert hash(curve) == hash(arraw.ToneCurve([(0, 0), (0.3, 0.7), (1, 1)]))
    assert curve.replace(points=[(0, 0), (1, 1)]).is_identity
    with pytest.raises(TypeError):
        arraw.ToneCurve([(0, 0), (1,)])
    with pytest.raises(TypeError):
        arraw.ToneCurve([(0, True), (1, 1)])


def test_curve_points_may_be_given_in_any_order_and_are_sorted():
    expected = [(0.0, 0.0), (0.3, 0.7), (1.0, 1.0)]
    assert arraw.ToneCurve([(1, 1), (0.3, 0.7), (0, 0)]).points == expected
    assert arraw.ToneCurve().replace(points=[(1, 1), (0.3, 0.7), (0, 0)]).points == expected
    flat = arraw.DevelopSettings().with_(tone_curve_green=[(1, 1), (0.3, 0.7), (0, 0)])
    assert flat.tone_curve.green.points == expected
    # An end a rounding error off its x is snapped, as in the sidecar and on the command line.
    assert arraw.ToneCurve([(0, 0), (0.5, 0.5), (1.0000004, 1)]).points[-1] == (1.0, 1.0)


@pytest.mark.parametrize("point", [b"\x00\x00", bytearray(b"\x00\x01"), "01"])
def test_a_curve_point_is_not_bytes_or_text(point):
    with pytest.raises(TypeError):
        arraw.ToneCurve([point, (1, 1)])


def test_colour_grading_defaults():
    grading = arraw.DevelopSettings().color_grading
    assert grading == arraw.ColorGradingSettings()
    assert grading.shadows == arraw.GradeZone(hue=0.0, saturation=0.0)
    assert grading.midtones == grading.highlights == arraw.GradeZone()
    assert grading.balance == 0.0
    assert grading.blending == 50.0


def test_colour_grading_constructs_flat_sets_and_round_trips_json():
    settings = arraw.DevelopSettings(
        color_grading=arraw.ColorGradingSettings(
            shadows=arraw.GradeZone(hue=250.0, saturation=40.0),
            highlights=arraw.GradeZone(hue=70.0, saturation=25.0),
            balance=-20.0,
            blending=80.0,
        )
    )
    assert settings.color_grading.shadows.hue == 250.0
    assert settings.color_grading.midtones == arraw.GradeZone()
    flat = arraw.DevelopSettings().with_(
        grade_shadow_hue=250, grade_shadow_saturation=40,
        grade_highlight_hue=70, grade_highlight_saturation=25,
        grade_balance=-20, grade_blending=80,
    )
    assert flat == settings
    assert arraw.DevelopSettings.from_json(settings.to_json()) == settings
    assert settings.color_grading.shadows.replace(saturation=0.0) != settings.color_grading.shadows
    with pytest.raises(TypeError):
        arraw.DevelopSettings().with_(grade_shadow=0.5)


def test_vignette_defaults_construct_flat_and_round_trip_json():
    vignette = arraw.DevelopSettings().effects.vignette
    assert arraw.DevelopSettings().effects == arraw.EffectsSettings()
    assert vignette == arraw.VignetteSettings(amount=0.0, midpoint=50.0, feather=50.0)
    settings = arraw.DevelopSettings(
        effects=arraw.EffectsSettings(
            vignette=arraw.VignetteSettings(amount=-40.0, midpoint=30.0, feather=0.0)))
    flat = arraw.DevelopSettings().with_(vignette_amount=-40, vignette_midpoint=30,
                                         vignette_feather=0)
    assert flat == settings
    assert arraw.DevelopSettings.from_json(settings.to_json()) == settings


def test_grain_defaults_construct_flat_and_round_trip_json():
    grain = arraw.DevelopSettings().effects.grain
    assert grain == arraw.GrainSettings(amount=0.0, size=50.0, roughness=50.0,
                                        model=arraw.GrainModel.VALUE_NOISE, seed=0)
    settings = arraw.DevelopSettings(
        effects=arraw.EffectsSettings(
            grain=arraw.GrainSettings(amount=35.0, size=20.0, roughness=80.0, seed=4294967295)))
    flat = arraw.DevelopSettings().with_(grain_amount=35, grain_size=20, grain_roughness=80,
                                         grain_seed=4294967295)
    assert flat == settings
    assert arraw.DevelopSettings.from_json(settings.to_json()) == settings
    assert '"grainModel": "valueNoise"' in settings.to_json()
    # A seed is a whole 32-bit number: nothing else, and no bool, is taken.
    for bad in (-1, 2**32, 1.5, True):
        with pytest.raises(TypeError):
            arraw.GrainSettings(seed=bad)
    with pytest.raises(TypeError):
        arraw.GrainSettings(model=0)


def test_noise_reduction_defaults_construct_flat_and_round_trip_json():
    noise = arraw.DevelopSettings().noise_reduction
    assert noise == arraw.NoiseReductionSettings(
        luminance=0.0, luminance_detail=50.0, color=0.0, color_smoothness=50.0,
        luminance_filter=arraw.LuminanceNoiseFilter.BILATERAL)
    flat = arraw.DevelopSettings().with_(luminance_noise_reduction=40, color_noise_reduction=25,
                                         color_noise_smoothness=80)
    assert flat.noise_reduction.luminance == 40.0
    assert flat.noise_reduction.color_smoothness == 80.0
    back = arraw.DevelopSettings.from_json(flat.to_json())
    assert back == flat


def test_presence_defaults_construct_flat_and_round_trip_json():
    assert arraw.DevelopSettings().presence == arraw.PresenceSettings(
        texture=0.0, clarity=0.0, dehaze=0.0)
    flat = arraw.DevelopSettings().with_(texture=20, clarity=-35, dehaze=60)
    assert flat.presence == arraw.PresenceSettings(texture=20.0, clarity=-35.0, dehaze=60.0)
    assert arraw.DevelopSettings.from_json(flat.to_json()) == flat
    assert '"clarity": -35' in flat.to_json()


def test_choose_grain_seed_is_the_one_policy():
    off = arraw.GrainSettings()
    on = arraw.GrainSettings(amount=30.0)
    # Left off, or turned off: kept.
    assert arraw.choose_grain_seed(off, off, lambda: 9) == 0
    assert arraw.choose_grain_seed(on, off, lambda: 9) == 0
    # Already on: kept, the fixed pattern of seed 0 included.
    assert arraw.choose_grain_seed(on, on.replace(amount=60.0), lambda: 9) == 0
    # Turned on with a seed: kept.
    assert arraw.choose_grain_seed(off, on.replace(seed=5), lambda: 9) == 5
    # Turned on without one: drawn from the entropy given, never 0, else the system's.
    assert arraw.choose_grain_seed(off, on, lambda: 0xDEADBEEF) == 0xDEADBEEF
    assert arraw.choose_grain_seed(off, on, lambda: 0) != 0
    assert arraw.choose_grain_seed(off, on) != 0
    with pytest.raises(TypeError):
        arraw.choose_grain_seed(off, on, lambda: -1)


def test_curves_construct_flat_set_and_round_trip_json():
    settings = arraw.DevelopSettings(
        tone_curve=arraw.ToneCurveSettings(
            luma=arraw.ToneCurve([(0, 0), (0.25, 0.2), (1, 1)]),
            blue=arraw.ToneCurve([(0, 0.1), (1, 1)]),
        )
    )
    assert settings.tone_curve.luma.points[1] == (0.25, 0.2)
    assert settings.tone_curve.red.is_identity
    flat = arraw.DevelopSettings().with_(
        tone_curve_luma=[(0, 0), (0.25, 0.2), (1, 1)],
        tone_curve_blue=arraw.ToneCurve([(0, 0.1), (1, 1)]),
    )
    assert flat == settings
    assert arraw.DevelopSettings.from_json(settings.to_json()) == settings
    assert arraw.DevelopSettings() != settings
    with pytest.raises(TypeError):
        arraw.DevelopSettings().with_(tone_curve=0.5)


@pytest.mark.parametrize(
    "obj, attr, value",
    [
        (arraw.ToneSettings(), "exposure", 1.0),
        (arraw.ColorSettings(), "tint", 3.0),
        (arraw.GeometrySettings(), "rotation", arraw.QuarterTurn.CLOCKWISE_90),
        (arraw.UprightCropRect(), "left", 0.1),
        (arraw.CropRatio(1.5), "width_over_height", 2.0),
        (arraw.DevelopSettings(), "tone", arraw.ToneSettings()),
        (arraw.ImageSize(1, 2), "width", 5),
    ],
)
def test_frozen_assignment_raises(obj, attr, value):
    with pytest.raises(AttributeError):
        setattr(obj, attr, value)


def test_nested_mutation_is_impossible():
    s = arraw.DevelopSettings()
    with pytest.raises(AttributeError):
        s.tone.exposure = 1.0
    assert s.tone.exposure == 0.0


def test_no_dynamic_attributes():
    with pytest.raises(AttributeError):
        arraw.ToneSettings().nonsense = 1


def test_replace_returns_modified_copy():
    tone = arraw.ToneSettings(exposure=1.0, contrast=10.0)
    changed = tone.replace(contrast=-5.0)
    assert changed.contrast == -5.0
    assert changed.exposure == 1.0
    assert tone.contrast == 10.0
    assert changed is not tone


def test_replace_nested():
    s = arraw.DevelopSettings()
    s2 = s.replace(tone=arraw.ToneSettings(exposure=2.0))
    assert s2.tone.exposure == 2.0
    assert s2.geometry == s.geometry
    assert s.tone.exposure == 0.0


def test_replace_unknown_key_is_type_error():
    with pytest.raises(TypeError):
        arraw.ToneSettings().replace(bogus=1)


def test_replace_with_nothing_is_equal():
    t = arraw.ToneSettings(exposure=0.5)
    assert t.replace() == t


def test_keyword_constructor_rejects_unknown_keywords():
    with pytest.raises(TypeError):
        arraw.ToneSettings(bogus=1)


def test_frozen_settings_constructors_are_keyword_only():
    with pytest.raises(TypeError):
        arraw.ToneSettings(1.0, 2.0)
    assert arraw.CropRatio(1.5) == arraw.CropRatio(width_over_height=1.5)
    assert arraw.UprightCropRect(0.1, 0.2, 0.9, 0.8).right == pytest.approx(0.9)


def test_equality_and_hash():
    a = arraw.ToneSettings(exposure=0.5)
    b = arraw.ToneSettings(exposure=0.5)
    c = arraw.ToneSettings(exposure=0.6)
    assert a == b and a != c
    assert hash(a) == hash(b)
    assert len({a, b, c}) == 2
    assert hash(arraw.DevelopSettings()) == hash(arraw.DevelopSettings())
    assert hash(arraw.ImageSize(3, 4)) == hash(arraw.ImageSize(3, 4))
    assert arraw.ImageSize(3, 4) != arraw.ImageSize(4, 3)


def test_crop_aspect_variants_are_distinct():
    free, orig, ratio = arraw.FreeCropAspect(), arraw.OriginalCropAspect(), arraw.CropRatio(1.5)
    assert free != orig
    assert free == arraw.FreeCropAspect()
    assert ratio == arraw.CropRatio(1.5)
    assert ratio != arraw.CropRatio(2.0)
    assert ratio.width_over_height == 1.5
    assert len({free, orig, ratio}) == 3


@pytest.mark.parametrize(
    "aspect", [arraw.FreeCropAspect(), arraw.OriginalCropAspect(), arraw.CropRatio(2.0)]
)
def test_crop_aspect_lands_in_settings(aspect):
    crop = arraw.CropSettings(aspect=aspect)
    assert crop.aspect == aspect
    assert type(crop.aspect) is type(aspect)
    assert arraw.GeometrySettings(crop=crop).crop.aspect == aspect


def test_crop_rectangle_roundtrip():
    rect = arraw.UprightCropRect(0.1, 0.2, 0.9, 0.8)
    crop = arraw.CropSettings(rectangle=rect)
    assert crop.rectangle == rect
    assert (rect.left, rect.top, rect.right, rect.bottom) == pytest.approx((0.1, 0.2, 0.9, 0.8))


def test_repr_is_readable_and_evaluable():
    s = arraw.DevelopSettings(
        tone=arraw.ToneSettings(exposure=0.5),
        geometry=arraw.GeometrySettings(
            crop=arraw.CropSettings(aspect=arraw.CropRatio(1.5)),
            rotation=arraw.QuarterTurn.CLOCKWISE_90,
        ),
        color=arraw.ColorSettings(white_balance=arraw.WhiteBalanceMode.CUSTOM, temperature=5200.0),
    )
    text = repr(s)
    assert "exposure=0.5" in text and "CropRatio" in text and "temperature=5200" in text
    # The repr is constructor syntax, so evaluating it rebuilds an equal object.
    assert eval(text, vars(arraw)) == s


@pytest.mark.parametrize(
    "obj",
    [arraw.ToneSettings(exposure=0.25), arraw.ColorSettings(), arraw.FreeCropAspect(),
     arraw.CropRatio(1.5), arraw.UprightCropRect(0.1, 0.1, 0.8, 0.9), arraw.ImageSize(3, 4)],
)
def test_repr_roundtrip(obj):
    assert eval(repr(obj), vars(arraw)) == obj


def test_base_look_is_a_string_id_that_defaults_to_linear():
    assert arraw.DevelopSettings().tone.base_look == "linear"
    assert arraw.DevelopSettings().with_(base_look="standard").tone.base_look == "standard"
    assert arraw.ToneSettings(base_look="standard").base_look == "standard"
    with pytest.raises(TypeError):
        arraw.ToneSettings(base_look=3)


def test_with_refuses_a_look_this_build_does_not_know():
    with pytest.raises(ValueError):
        arraw.DevelopSettings().with_(base_look="vivid")
    with pytest.raises(ValueError):
        arraw.DevelopSettings().with_(base_look="Standard")


def test_base_looks_lists_the_catalogue_oldest_first():
    looks = arraw.base_looks()
    assert [look.id for look in looks][:2] == ["linear", "standard"]
    assert all(isinstance(look, arraw.BaseLookInfo) for look in looks)
    assert {look.id: look.name for look in looks}["standard"] == "Standard"
    assert all(look.offered for look in looks)
    # The default for a RAW is one of the listed looks.
    assert "standard" in {look.id for look in looks}
