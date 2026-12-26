// Cài đặt đồ họa mặc định cho iPhone, đặt qua ConVar của game ngay khi Console đọc config xong (trước LoadGameContent).
//  - master_texture_limit 1: chỉ đặt MỘT lần rồi cho game lưu config; sau đó người chơi đổi trong cài đặt thì giữ nguyên.
//    (Log v10: config.cfg của bản trước đưa giá trị về 0, nên đặt ở Boot là không đủ.)
//  - pp_ao 0: luôn tắt. AO MultiScaleVO cần compute shader chưa chuyển sang Metal; log v12: "Kernel 'MultiScaleVODownsample1' not found".
//  - Thermal profile v2: tắt soft particles & screen distortion (giảm băng thông GPU/depth), giới hạn bóng & xác, khóa 60 FPS.
using System;
using System.IO;
using UnityEngine;

namespace RoR2iOS
{
    public class DefaultSettings : MonoBehaviour
    {
        public static void Install()
        {
            var go = new GameObject("R2DefaultSettings");
            DontDestroyOnLoad(go);
            go.hideFlags = HideFlags.HideAndDontSave;
            go.AddComponent<DefaultSettings>();
        }

        void Update()
        {
            if (!RoR2.Console.loadingIsComplete) return;
            enabled = false;
            try
            {
                // Always enforce Metal-safe & thermal-critical ConVars
                Set("pp_ao", "0");
                Set("pp_motionblur", "0");
                Set("r_softparticles", "0");
                Set("pp_screendistortion", "0");
                Set("fps_max", "60");

                // One-time thermal defaults (bump suffix to re-apply defaults in future builds)
                var mark = Path.Combine(Environment.CurrentDirectory, "mac_dinh_2.txt");
                if (!File.Exists(mark))
                {
                    Set("master_texture_limit", "1");
                    Set("r_foliagewind", "0");
                    Set("shadow_resolution", "Low");
                    Set("shadow_cascades", "1");
                    Set("shadow_distance", "45");
                    Set("corpses_max", "8");
                    Set("corpses_disposal", "Hard");
                    Set("pp_aa", "Off");
                    RoR2.Console.instance.SaveArchiveConVars();
                    File.WriteAllText(mark, "2");
                }
                Debug.Log("[R2] cai dat: masterTextureLimit = " + QualitySettings.masterTextureLimit);
            }
            catch (Exception e) { Debug.LogError("[R2] DefaultSettings loi: " + e); }
        }

        static void Set(string name, string value)
        {
            var v = RoR2.Console.instance.FindConVar(name);
            if (v == null) { Debug.LogError("[R2] khong thay convar " + name); return; }
            var old = v.GetString();
            v.AttemptSetString(value);
            Debug.Log($"[R2] {name}: {old} -> {v.GetString()}");
        }
    }
}
