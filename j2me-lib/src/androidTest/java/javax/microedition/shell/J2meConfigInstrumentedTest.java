package javax.microedition.shell;

import android.util.SparseIntArray;

import androidx.test.ext.junit.runners.AndroidJUnit4;

import org.junit.Test;
import org.junit.runner.RunWith;

import java.lang.reflect.Method;

import ru.playsoftware.j2meloader.config.ProfileModel;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

@RunWith(AndroidJUnit4.class)
public class J2meConfigInstrumentedTest {
    private static final String COMPLETE_PROFILE_JSON = "{"
            + "\"Version\":3,"
            + "\"ScreenWidth\":240,"
            + "\"ScreenHeight\":320,"
            + "\"ScreenBackgroundColor\":13684944,"
            + "\"ScreenScaleRatio\":100,"
            + "\"Orientation\":0,"
            + "\"ScreenScaleToFit\":true,"
            + "\"ScreenKeepAspectRatio\":true,"
            + "\"ScreenScaleType\":1,"
            + "\"ScreenGravity\":1,"
            + "\"ScreenFilter\":false,"
            + "\"ImmediateMode\":false,"
            + "\"HwAcceleration\":false,"
            + "\"GraphicsMode\":1,"
            + "\"M3GForceDisableLighting\":true,"
            + "\"SoundBank\":\"test.sf2\","
            + "\"DisablePause\":false,"
            + "\"Shader\":null,"
            + "\"ParallelRedrawScreen\":true,"
            + "\"ShowFps\":true,"
            + "\"FpsLimit\":60,"
            + "\"ForceFullscreen\":false,"
            + "\"FontSizeSmall\":18,"
            + "\"FontSizeMedium\":22,"
            + "\"FontSizeLarge\":26,"
            + "\"FontApplyDimensions\":false,"
            + "\"FontAntiAlias\":true,"
            + "\"TouchInput\":true,"
            + "\"ShowKeyboard\":false,"
            + "\"VirtualKeyboardType\":0,"
            + "\"ButtonShape\":0,"
            + "\"VirtualKeyboardAlpha\":64,"
            + "\"VirtualKeyboardForceOpacity\":false,"
            + "\"VirtualKeyboardFeedback\":false,"
            + "\"VirtualKeyboardDelay\":0,"
            + "\"VirtualKeyboardColorBackground\":13684944,"
            + "\"VirtualKeyboardColorBackgroundSelected\":128,"
            + "\"VirtualKeyboardColorForeground\":128,"
            + "\"VirtualKeyboardColorForegroundSelected\":16777215,"
            + "\"VirtualKeyboardColorOutline\":16777215,"
            + "\"Layout\":0,"
            + "\"KeyCodeMap\":{\"19\":-1,\"20\":-2},"
            + "\"KeyMappings\":{\"96\":-5,\"97\":-6},"
            + "\"SystemProperties\":\"microedition.locale: en-US\""
            + "}";

    @Test
    public void completeProfileAndSparseMappingsRoundTrip() {
        J2meConfig config = new J2meConfig().clear().setJson(COMPLETE_PROFILE_JSON);

        assertEquals(J2meConfig.getSupportedKeys(), config.asMap().keySet());
        SparseIntArray codeMap = (SparseIntArray) config.get(J2meConfig.Keys.KEY_CODE_MAP);
        SparseIntArray mappings = (SparseIntArray) config.get(J2meConfig.Keys.KEY_MAPPINGS);
        assertEquals(-1, codeMap.get(19));
        assertEquals(-2, codeMap.get(20));
        assertEquals(-5, mappings.get(96));
        assertEquals(-6, mappings.get(97));

        J2meConfig restored = new J2meConfig().clear().setJson(config.toJson());
        assertEquals(J2meConfig.getSupportedKeys(), restored.asMap().keySet());
        assertEquals(-6,
                ((SparseIntArray) restored.get(J2meConfig.Keys.KEY_MAPPINGS)).get(97));
    }

    @Test
    public void externalOutputOverridesHostControlledProfileValues() throws Exception {
        J2meConfig config = new J2meConfig().clear().setJson(COMPLETE_PROFILE_JSON);
        ProfileModel profile = new ProfileModel();

        Method applyTo = J2meConfig.class.getDeclaredMethod("applyTo", ProfileModel.class);
        applyTo.setAccessible(true);
        applyTo.invoke(config, profile);

        assertEquals(240, profile.screenWidth);
        assertEquals(320, profile.screenHeight);
        assertTrue(profile.touchInput);
        assertEquals(60, profile.fpsLimit);
        assertEquals(0, profile.graphicsMode);
        assertFalse(profile.parallelRedrawScreen);
        assertFalse(profile.showFps);
        assertNull(profile.shader);
    }
}
