// Thermal & GPU power optimization for iPhone 15 Pro (A17 Pro, 2556x1179 OLED).
// Self-registers via [RuntimeInitializeOnLoadMethod] so Boot.cs does not need edits.
//
// Key thermal reductions (while keeping stable 60 FPS & crisp visuals):
//  1. Aspect-preserving native Metal resolution scaling (0.78x -> 1994x920 on iPhone 15 Pro:
//     -39.1% shaded pixels, still ~355 PPI on 6.1" screen, zero extra blit, zero depth mismatch).
//  2. Scene-load PostProcessVolume sanitization: disables HopooSSR (16-step raymarch),
//     MotionBlur, AmbientOcclusion, DepthOfField while keeping RampFog & ColorGrading intact.
//  3. Mobile-safe QualitySettings caps (realtimeReflectionProbes=false, TwoBones skinning,
//     pixelLightCount=1, particleRaycastBudget=32, softParticles=false).
//  4. Pause-screen thermal cooldown: drops targetFrameRate to 30 FPS while paused,
//     immediately restores 60 FPS on resume.
using System;
using RoR2;
using UnityEngine;
using UnityEngine.Rendering.PostProcessing;
using UnityEngine.SceneManagement;

namespace RoR2iOS
{
    public class ThermalOpt : MonoBehaviour
    {
        public const float DefaultResolutionScale = 0.78f;
        public const int ActiveFrameRate = 60;
        public const int PausedFrameRate = 30;

        static ThermalOpt instance;
        bool appliedPostConsole;
        bool wasPaused;
        int nativeW;
        int nativeH;

        [RuntimeInitializeOnLoadMethod(RuntimeInitializeLoadType.AfterSceneLoad)]
        static void AutoInstall()
        {
            if (instance != null) return;
            var go = new GameObject("RoR2iOS_ThermalOpt");
            DontDestroyOnLoad(go);
            go.hideFlags = HideFlags.HideAndDontSave;
            instance = go.AddComponent<ThermalOpt>();
        }

        void Awake()
        {
            CacheNativeResolution();
            ApplyQualityCaps();
            ApplyScaledResolution(DefaultResolutionScale);
            Application.targetFrameRate = ActiveFrameRate;
            SceneManager.sceneLoaded += OnSceneLoaded;
            SanitizePostProcessVolumes();
        }

        void OnDestroy()
        {
            SceneManager.sceneLoaded -= OnSceneLoaded;
        }

        void CacheNativeResolution()
        {
            int dw = Display.main != null ? Display.main.systemWidth : Screen.width;
            int dh = Display.main != null ? Display.main.systemHeight : Screen.height;
            // Ensure landscape orientation (width >= height)
            nativeW = Mathf.Max(dw, dh);
            nativeH = Mathf.Min(dw, dh);
            if (nativeW < 640 || nativeH < 360)
            {
                nativeW = Mathf.Max(Screen.width, Screen.height);
                nativeH = Mathf.Min(Screen.width, Screen.height);
            }
        }

        void ApplyScaledResolution(float scale)
        {
            if (nativeW <= 0 || nativeH <= 0) return;
            scale = Mathf.Clamp(scale, 0.55f, 1.0f);
            // Round to even dimensions for Metal / TBDR tile alignment
            int targetW = ((int)Mathf.Round(nativeW * scale)) & ~1;
            int targetH = ((int)Mathf.Round(nativeH * scale)) & ~1;
            if (targetW < 640 || targetH < 360) return;
            if (Screen.width != targetW || Screen.height != targetH)
            {
                Screen.SetResolution(targetW, targetH, true);
                Debug.Log($"[R2] ThermalOpt resolution: {nativeW}x{nativeH} -> {targetW}x{targetH} ({scale:F2}x)");
            }
        }

        static void ApplyQualityCaps()
        {
            QualitySettings.vSyncCount = 0;
            QualitySettings.softParticles = false;
            QualitySettings.realtimeReflectionProbes = false;
            QualitySettings.skinWeights = SkinWeights.TwoBones;
            QualitySettings.pixelLightCount = 1;
            QualitySettings.particleRaycastBudget = 32;
            QualitySettings.antiAliasing = 0;
            QualitySettings.anisotropicFiltering = AnisotropicFiltering.Disable;
            if (QualitySettings.shadowDistance > 45f)
                QualitySettings.shadowDistance = 45f;
            if (QualitySettings.shadowCascades > 1)
                QualitySettings.shadowCascades = 1;
        }

        void OnSceneLoaded(Scene scene, LoadSceneMode mode)
        {
            ApplyQualityCaps();
            SanitizePostProcessVolumes();
        }

        static void SanitizePostProcessVolumes()
        {
            try
            {
                var volumes = FindObjectsOfType<PostProcessVolume>(true);
                int disabledCount = 0;
                for (int i = 0; i < volumes.Length; i++)
                {
                    var vol = volumes[i];
                    if (vol == null) continue;
                    var profile = vol.sharedProfile;
                    if (profile == null) continue;

                    if (profile.TryGetSettings(out HopooSSR ssr) && ssr.active)
                    {
                        ssr.active = false;
                        disabledCount++;
                    }
                    if (profile.TryGetSettings(out AmbientOcclusion ao) && ao.active)
                    {
                        ao.active = false;
                        disabledCount++;
                    }
                    if (profile.TryGetSettings(out MotionBlur mb) && mb.active)
                    {
                        mb.active = false;
                        disabledCount++;
                    }
                    if (profile.TryGetSettings(out DepthOfField dof) && dof.active)
                    {
                        dof.active = false;
                        disabledCount++;
                    }
                }
                if (disabledCount > 0)
                    Debug.Log($"[R2] ThermalOpt disabled {disabledCount} heavy PP effects on scene volumes");
            }
            catch (Exception e)
            {
                Debug.LogWarning("[R2] ThermalOpt PP sanitize skipped: " + e.Message);
            }
        }

        void Update()
        {
            // Re-apply after RoR2.Console finishes reading config.cfg (which may contain a desktop resolution)
            if (!appliedPostConsole && RoR2.Console.loadingIsComplete)
            {
                appliedPostConsole = true;
                ApplyQualityCaps();
                ApplyScaledResolution(DefaultResolutionScale);
                Application.targetFrameRate = ActiveFrameRate;
            }

            // Pause-menu thermal cooldown: drop to 30 FPS when paused, immediately restore 60 FPS on resume
            bool paused = Run.instance != null && PauseManager.PauseScreenIsOpen();
            if (paused != wasPaused)
            {
                wasPaused = paused;
                Application.targetFrameRate = paused ? PausedFrameRate : ActiveFrameRate;
            }
        }
    }
}
