using System.Collections;
using System.Collections.Generic;
using RoR2;
using RoR2.UI;
using TMPro;
using UnityEngine;
using UnityEngine.UI;

namespace RoR2iOS
{
    // Native iOS/Metal port of MetalSafeBars (no BepInEx required).
    // Replaces broken custom HealthBar UI shader materials on Metal with UI/Default
    // so enemy & player health bars render in full color instead of black rectangles.
    public class HealthBarFix : MonoBehaviour
    {
        static HealthBarFix instance;
        internal static Sprite WhiteSprite;
        internal static Material UiDefaultMat;

        readonly HashSet<GameObject> seen = new HashSet<GameObject>();
        readonly HashSet<GameObject> patchedPrefabs = new HashSet<GameObject>();

        public static void Install()
        {
            if (instance != null) return;
            var go = new GameObject("RoR2iOS_HealthBarFix");
            DontDestroyOnLoad(go);
            instance = go.AddComponent<HealthBarFix>();
            Debug.Log("[R2] HealthBarFix (MetalSafeBars native) da cai dat");
        }

        void Awake()
        {
            EnsureResources();
            StartCoroutine(ScanLoop());
        }

        static void EnsureResources()
        {
            if (WhiteSprite == null)
            {
                var tex = new Texture2D(2, 2, TextureFormat.RGBA32, false);
                var w = Color.white;
                tex.SetPixels(new[] { w, w, w, w });
                tex.Apply();
                WhiteSprite = Sprite.Create(tex, new Rect(0f, 0f, 2f, 2f), new Vector2(0.5f, 0.5f), 100f);
            }
            if (UiDefaultMat == null)
            {
                var sh = Shader.Find("UI/Default");
                if (sh != null) UiDefaultMat = new Material(sh);
            }
        }

        IEnumerator ScanLoop()
        {
            var wait = new WaitForSeconds(1.5f);
            while (true)
            {
                if (Run.instance != null)
                {
                    try { AttachToHealthBars(); }
                    catch (System.Exception e) { Debug.LogError("[R2] HealthBarFix loi: " + e.Message); }
                }
                yield return wait;
            }
        }

        void AttachToHealthBars()
        {
            // Clean up destroyed references occasionally
            if (seen.Count > 256) seen.RemoveWhere(go => go == null);

            var bars = FindObjectsOfType<HealthBar>(true);
            for (int i = 0; i < bars.Length; i++)
            {
                var hb = bars[i];
                if (hb == null) continue;
                var go = hb.gameObject;
                if (go == null || seen.Contains(go)) continue;

                // Patch the bar prefab itself once so newly pooled bar segments are safe from frame 0
                if (hb.style != null && hb.style.barPrefab != null && patchedPrefabs.Add(hb.style.barPrefab))
                {
                    HealthBarItemFixer.PatchHierarchy(hb.style.barPrefab, true);
                }

                if (HasComponentNamedInParents(go, "BossHealthBar"))
                {
                    seen.Add(go);
                    continue;
                }

                var fixer = go.GetComponent<HealthBarItemFixer>();
                if (fixer == null) fixer = go.AddComponent<HealthBarItemFixer>();
                fixer.Init(go);
                seen.Add(go);
            }
        }

        static bool HasComponentNamedInParents(GameObject go, string typeName)
        {
            var comps = go.GetComponentsInParent<Component>(true);
            for (int i = 0; i < comps.Length; i++)
            {
                var c = comps[i];
                if (c != null && c.GetType().Name == typeName) return true;
            }
            return false;
        }
    }

    public class HealthBarItemFixer : MonoBehaviour
    {
        static readonly List<Image> s_imgBuf = new List<Image>(16);
        static readonly List<TMP_Text> s_tmpBuf = new List<TMP_Text>(8);

        GameObject root;
        float nextScan;
        int lastChildrenHash;

        public void Init(GameObject target)
        {
            root = target;
            ForcePatch();
        }

        void OnEnable()
        {
            if (root != null) ForcePatch();
        }

        void OnTransformChildrenChanged()
        {
            if (root != null) ForcePatch();
        }

        void LateUpdate()
        {
            if (root == null || Time.time < nextScan) return;
            nextScan = Time.time + 1.0f;
            int h = ComputeChildrenHash();
            if (h != lastChildrenHash)
            {
                lastChildrenHash = h;
                PatchHierarchy(root, true);
            }
            else
            {
                PatchHierarchy(root, false);
            }
        }

        void ForcePatch()
        {
            PatchHierarchy(root, true);
            lastChildrenHash = ComputeChildrenHash();
        }

        int ComputeChildrenHash()
        {
            if (root == null) return 0;
            int h = 17;
            s_imgBuf.Clear();
            root.GetComponentsInChildren<Image>(true, s_imgBuf);
            for (int i = 0; i < s_imgBuf.Count; i++)
                if (s_imgBuf[i] != null) h = h * 31 + s_imgBuf[i].GetInstanceID();
            s_tmpBuf.Clear();
            root.GetComponentsInChildren<TMP_Text>(true, s_tmpBuf);
            for (int i = 0; i < s_tmpBuf.Count; i++)
                if (s_tmpBuf[i] != null) h = h * 31 + s_tmpBuf[i].GetInstanceID();
            return h;
        }

        internal static void PatchHierarchy(GameObject target, bool fixFill)
        {
            if (target == null) return;
            s_imgBuf.Clear();
            target.GetComponentsInChildren<Image>(true, s_imgBuf);
            for (int i = 0; i < s_imgBuf.Count; i++)
            {
                var img = s_imgBuf[i];
                if (img == null) continue;

                if (img.sprite == null && HealthBarFix.WhiteSprite != null)
                    img.sprite = HealthBarFix.WhiteSprite;

                // Always assign UI/Default (or null -> built-in UI/Default) so Metal renders vertex colors properly
                if (HealthBarFix.UiDefaultMat != null)
                {
                    if (img.material != HealthBarFix.UiDefaultMat)
                        img.material = HealthBarFix.UiDefaultMat;
                }
                else if (img.material != null)
                {
                    img.material = null;
                }

                if (img.maskable) img.maskable = false;
                if (img.useSpriteMesh) img.useSpriteMesh = false;

                var c = img.color;
                if (c.a <= 0f)
                {
                    c.a = 1f;
                    img.color = c;
                }

                if (fixFill && img.type == Image.Type.Filled)
                {
                    img.fillMethod = Image.FillMethod.Horizontal;
                    img.fillOrigin = 0;
                }
            }

            s_tmpBuf.Clear();
            target.GetComponentsInChildren<TMP_Text>(true, s_tmpBuf);
            for (int i = 0; i < s_tmpBuf.Count; i++)
            {
                var t = s_tmpBuf[i];
                if (t == null) continue;
                try
                {
                    if (t.font != null && t.font.material != null && t.fontMaterial != t.font.material)
                        t.fontMaterial = t.font.material;
                }
                catch { }
            }
        }
    }
}
