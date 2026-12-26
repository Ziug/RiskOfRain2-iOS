using System;
using System.Collections.Generic;
using Rewired;
using RoR2;
using RoR2.UI;
using UnityEngine;
using UnityEngine.UI;

namespace RoR2iOS
{
    [DefaultExecutionOrder(-50)]
    public class TouchControls : MonoBehaviour
    {
        static TouchControls instance;

        readonly TouchInputEngine engine = TouchInputEngine.CreateDefault();
        TouchLayoutStore layoutStore;

        Canvas canvas;
        GraphicRaycaster raycaster;
        RectTransform safeRoot;
        GameObject combatGroup;
        GameObject topMenuGroup;
        GameObject topItemsGroup;
        GameObject pauseEditGroup;
        GameObject editorOverlayGroup;

        Rect lastSafeArea;
        int lastW, lastH;

        // Joystick UI
        RectTransform joyBase;
        RectTransform joyKnob;
        Image joyBaseImg;
        Image joyKnobImg;
        Vector2 joyHomeAnchored;

        // Layout Editor UI
        RectTransform btnEditLayoutRect;
        Image btnEditLayoutImg;
        RectTransform btnSaveRect;
        RectTransform btnResetRect;
        RectTransform btnCancelRect;
        bool isEditingLayout;
        int dragFingerId = -1;
        string dragControlId;
        Vector2 dragOffsetSafe;

        // Reusable per-frame buffer & cached delegates (zero GC)
        readonly List<TouchSample> touchBuffer = new List<TouchSample>(16);
        Func<string, TouchVec2, bool> hitTestButtonDelegate;
        Func<TouchVec2, bool> hitTestJoystickDelegate;
        Action<TouchVec2> onJoystickBeganDelegate;
        Action<string> onUtilityTappedDelegate;

        // Colors
        static readonly Color ColIdle = new Color(0.08f, 0.11f, 0.16f, 0.52f);
        static readonly Color ColJoyBaseActive = new Color(0.92f, 0.68f, 0.24f, 0.55f);
        static readonly Color ColJoyKnobActive = new Color(1f, 0.88f, 0.55f, 0.90f);
        static readonly Color ColJoyKnobIdle = new Color(1f, 1f, 1f, 0.60f);
        static readonly Color ColActive = new Color(0.92f, 0.68f, 0.24f, 0.82f);
        static readonly Color ColShootIdle = new Color(0.75f, 0.28f, 0.18f, 0.58f);
        static readonly Color ColShootActive = new Color(0.98f, 0.45f, 0.22f, 0.88f);
        static readonly Color ColSprintOn = new Color(0.32f, 0.78f, 0.55f, 0.72f);
        static readonly Color ColEditorIdle = new Color(0.20f, 0.34f, 0.52f, 0.76f);
        static readonly Color ColEditorDrag = new Color(0.95f, 0.72f, 0.25f, 0.92f);
        static readonly Color ColEditorSave = new Color(0.18f, 0.62f, 0.36f, 0.92f);
        static readonly Color ColEditorReset = new Color(0.72f, 0.44f, 0.16f, 0.92f);
        static readonly Color ColEditorCancel = new Color(0.62f, 0.22f, 0.22f, 0.92f);
        static readonly Color ColText = new Color(1f, 1f, 1f, 0.94f);
        static readonly Color ColIconReady = new Color(1f, 1f, 1f, 0.96f);
        static readonly Color ColIconCooldown = new Color(0.42f, 0.44f, 0.48f, 0.92f);
        static readonly Color ColRunIconIdle = new Color(0.55f, 0.95f, 0.62f, 0.92f);
        static readonly Color ColRunIconActive = new Color(0.24f, 0.96f, 0.42f, 1.00f);
        static readonly Color ColUseIdle = new Color(0.24f, 0.20f, 0.04f, 0.64f);
        static readonly Color ColUseActive = new Color(0.96f, 0.80f, 0.18f, 0.90f);
        static readonly Color ColUseIconIdle = new Color(1.00f, 0.86f, 0.20f, 0.98f);
        static readonly Color ColUseIconActive = new Color(1.00f, 0.96f, 0.58f, 1.00f);
        static readonly Color ColCooldownOverlay = new Color(0.02f, 0.03f, 0.05f, 0.66f);

        static readonly string[] SmallInts = BuildSmallIntStrings();
        static string[] BuildSmallIntStrings()
        {
            var arr = new string[1000];
            for (int i = 0; i < arr.Length; i++) arr[i] = i.ToString();
            return arr;
        }
        static string FormatSmallInt(int v)
        {
            if (v <= 0) return string.Empty;
            return v < SmallInts.Length ? SmallInts[v] : "999";
        }

        sealed class TouchBtnView
        {
            public string id;
            public bool isCircle;
            public RectTransform rect;
            public Image bg;
            public Image iconImg;
            public Image cooldownFillImg;
            public Text cooldownText;
            public Text stockText;
            public Text fallbackLabel;
            public Color idleColor;
            public Color activeColor;
            public TouchButtonState state;
            public SkillSlot skillSlot = SkillSlot.None;
            public bool isEquipment;

            // Dirty-check caches (zero GC)
            public Sprite lastIconSprite;
            public int lastCooldownInt = -1;
            public int lastStockInt = -2;
            public int lastFillBucket = -1;
            public bool lastIconVisible;
            public bool lastFallbackVisible = true;
            public bool lastReady = true;
            public bool lastObjActive = true;
        }

        readonly List<TouchBtnView> btnViews = new List<TouchBtnView>();
        readonly Dictionary<string, TouchBtnView> btnViewsById = new Dictionary<string, TouchBtnView>(StringComparer.Ordinal);
        TouchBtnView viewItems;
        TouchBtnView viewSprint;
        TouchBtnView viewShoot;
        TouchBtnView viewM2;
        TouchBtnView viewShift;
        TouchBtnView viewUlt;
        TouchBtnView viewEq;
        TouchBtnView viewUse;

        Sprite circleSprite;
        Sprite roundedSquareSprite;
        Sprite whiteSprite;
        Sprite knobSprite;
        Sprite pillSprite;
        Sprite runSprite;
        Sprite jumpSprite;
        Sprite interactSprite;
        Sprite itemsSprite;
        Sprite menuSprite;
        Font uiFont;

        HUD cachedHud;
        bool hudIconsScanned;
        EquipmentIndex lastEqIndex = EquipmentIndex.None;
        float eqCooldownPeak = 1f;
        CharacterBody cachedDriverBody;
        InteractionDriver cachedInteractionDriver;

        sealed class UnityLayoutStorage : ITouchLayoutStorage
        {
            const string PrefKey = "RoR2iOS_TouchLayout_v1";
            readonly string filePath;

            public UnityLayoutStorage()
            {
                string dir = Application.persistentDataPath;
                filePath = string.IsNullOrEmpty(dir) ? null : System.IO.Path.Combine(dir, "touch_layout.json");
            }

            public string Load()
            {
                if (!string.IsNullOrEmpty(filePath))
                {
                    try
                    {
                        if (System.IO.File.Exists(filePath))
                        {
                            string text = System.IO.File.ReadAllText(filePath);
                            if (!string.IsNullOrEmpty(text)) return text;
                        }
                    }
                    catch { }
                }

                try
                {
                    return PlayerPrefs.GetString(PrefKey, string.Empty);
                }
                catch
                {
                    return string.Empty;
                }
            }

            public void Save(string data)
            {
                if (!string.IsNullOrEmpty(filePath))
                {
                    try
                    {
                        string dir = System.IO.Path.GetDirectoryName(filePath);
                        if (!string.IsNullOrEmpty(dir) && !System.IO.Directory.Exists(dir))
                            System.IO.Directory.CreateDirectory(dir);
                        System.IO.File.WriteAllText(filePath, data ?? string.Empty);
                    }
                    catch { }
                }

                try
                {
                    PlayerPrefs.SetString(PrefKey, data ?? string.Empty);
                    PlayerPrefs.Save();
                }
                catch { }
            }

            public void Delete()
            {
                if (!string.IsNullOrEmpty(filePath))
                {
                    try
                    {
                        if (System.IO.File.Exists(filePath)) System.IO.File.Delete(filePath);
                    }
                    catch { }
                }

                try
                {
                    PlayerPrefs.DeleteKey(PrefKey);
                    PlayerPrefs.Save();
                }
                catch { }
            }
        }

        public static void Install()
        {
            if (instance != null) return;
            var go = new GameObject("RoR2iOS_TouchControls");
            DontDestroyOnLoad(go);
            instance = go.AddComponent<TouchControls>();
            Debug.Log("[R2] TouchControls da cai dat");
        }

        void Awake()
        {
            hitTestButtonDelegate = HitTestButtonCallback;
            hitTestJoystickDelegate = HitTestJoystickCallback;
            onJoystickBeganDelegate = OnJoystickBeganCallback;
            onUtilityTappedDelegate = OnUtilityTappedCallback;
            layoutStore = new TouchLayoutStore(new UnityLayoutStorage());
            BuildSpritesAndFont();
            BuildUI();
            ApplyLayoutToUI();
            HookRewired();
        }

        void OnDestroy()
        {
            if (instance == this)
            {
                Player.iosAxis = null;
                Player.iosButton = null;
                Player.iosButtonDown = null;
                Player.iosButtonStr = null;
                Player.iosButtonDownStr = null;
                instance = null;
            }
        }

        void OnApplicationFocus(bool hasFocus)
        {
            if (!hasFocus) ClearAllInputs();
        }

        void OnApplicationPause(bool pause)
        {
            if (pause) ClearAllInputs();
        }

        void HookRewired()
        {
            Player.iosAxis = OnGetAxis;
            Player.iosButton = OnGetButton;
            Player.iosButtonDown = OnGetButtonDown;
            Player.iosButtonStr = OnGetButtonStr;
            Player.iosButtonDownStr = OnGetButtonDownStr;
        }

        float OnGetAxis(int playerId, int actionId)
        {
            return engine.OnGetAxis(playerId, actionId);
        }

        bool OnGetButton(int playerId, int actionId)
        {
            return engine.OnGetButton(playerId, actionId, Time.inFixedTimeStep, Time.fixedTimeAsDouble);
        }

        bool OnGetButtonDown(int playerId, int actionId)
        {
            return engine.OnGetButtonDown(playerId, actionId);
        }

        bool OnGetButtonStr(int playerId, string actionName)
        {
            return engine.OnGetButtonStr(playerId, actionName, Time.frameCount);
        }

        bool OnGetButtonDownStr(int playerId, string actionName)
        {
            return engine.OnGetButtonDownStr(playerId, actionName, Time.frameCount);
        }

        void BuildSpritesAndFont()
        {
            try { uiFont = Font.CreateDynamicFontFromOSFont("Helvetica Neue", 28); } catch { }
            if (uiFont == null) uiFont = Resources.GetBuiltinResource<Font>("Arial.ttf");

            circleSprite = MakeCircleSprite(128, 0.065f, 0.90f);
            roundedSquareSprite = TouchIcons.MakeRoundedSquareFrameSprite(128, 22f, 5.5f);
            whiteSprite = TouchIcons.MakeWhiteSprite();
            knobSprite = MakeSolidDiscSprite(96);
            pillSprite = MakeRoundedRectSprite(160, 72, 24, 3);
            runSprite = TouchIcons.MakeRunSprite(128);
            jumpSprite = TouchIcons.MakeJumpSprite(128);
            interactSprite = TouchIcons.MakeInteractSprite(128);
            itemsSprite = TouchIcons.MakeItemsSprite(128);
            menuSprite = TouchIcons.MakeMenuSprite(128);
        }

        static Sprite MakeCircleSprite(int size, float borderFrac, float borderAlpha)
        {
            var tex = new Texture2D(size, size, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            float half = (size - 1) * 0.5f;
            float rOuter = half - 1.5f;
            float rInner = rOuter * (1f - borderFrac);
            var px = new Color[size * size];
            for (int y = 0; y < size; y++)
            {
                for (int x = 0; x < size; x++)
                {
                    float dx = x - half, dy = y - half;
                    float d = Mathf.Sqrt(dx * dx + dy * dy);
                    if (d > rOuter + 1f)
                    {
                        px[y * size + x] = Color.clear;
                    }
                    else if (d >= rInner)
                    {
                        float aa = Mathf.Clamp01(rOuter + 0.5f - d);
                        px[y * size + x] = new Color(1f, 1f, 1f, borderAlpha * aa);
                    }
                    else
                    {
                        float rim = Mathf.Clamp01((d - (rInner - 1.2f)) / 1.2f);
                        float a = Mathf.Lerp(0.75f, borderAlpha, rim);
                        px[y * size + x] = new Color(0.88f, 0.92f, 0.98f, a);
                    }
                }
            }
            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, size, size), new Vector2(0.5f, 0.5f));
        }

        static Sprite MakeSolidDiscSprite(int size)
        {
            var tex = new Texture2D(size, size, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            float half = (size - 1) * 0.5f;
            float r = half - 1.5f;
            var px = new Color[size * size];
            for (int y = 0; y < size; y++)
            {
                for (int x = 0; x < size; x++)
                {
                    float dx = x - half, dy = y - half;
                    float d = Mathf.Sqrt(dx * dx + dy * dy);
                    float aa = Mathf.Clamp01(r + 0.5f - d);
                    px[y * size + x] = new Color(1f, 1f, 1f, aa);
                }
            }
            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, size, size), new Vector2(0.5f, 0.5f));
        }

        static Sprite MakeRoundedRectSprite(int w, int h, int radius, int border)
        {
            var tex = new Texture2D(w, h, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            var px = new Color[w * h];
            float r = radius;
            for (int y = 0; y < h; y++)
            {
                for (int x = 0; x < w; x++)
                {
                    float cx = Mathf.Clamp(x, r, w - 1 - r);
                    float cy = Mathf.Clamp(y, r, h - 1 - r);
                    float d = Mathf.Sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
                    float edge = r - 1f;
                    if (d > edge + 1f)
                    {
                        px[y * w + x] = Color.clear;
                    }
                    else
                    {
                        float aa = Mathf.Clamp01(edge + 0.5f - d);
                        bool isBorder = d >= edge - border || x < border + 1 || x >= w - border - 1 || y < border + 1 || y >= h - border - 1;
                        px[y * w + x] = isBorder
                            ? new Color(1f, 1f, 1f, 0.88f * aa)
                            : new Color(0.88f, 0.92f, 0.98f, 0.72f * aa);
                    }
                }
            }
            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, w, h), new Vector2(0.5f, 0.5f));
        }

        static RectTransform CreateStretchGroup(string name, Transform parent)
        {
            var obj = new GameObject(name);
            obj.transform.SetParent(parent, false);
            var rt = obj.AddComponent<RectTransform>();
            rt.anchorMin = Vector2.zero;
            rt.anchorMax = Vector2.one;
            rt.offsetMin = Vector2.zero;
            rt.offsetMax = Vector2.zero;
            return rt;
        }

        void BuildUI()
        {
            var cObj = new GameObject("TouchCanvas");
            cObj.transform.SetParent(transform, false);
            canvas = cObj.AddComponent<Canvas>();
            canvas.renderMode = RenderMode.ScreenSpaceOverlay;
            canvas.sortingOrder = 5000;

            var scaler = cObj.AddComponent<CanvasScaler>();
            scaler.uiScaleMode = CanvasScaler.ScaleMode.ScaleWithScreenSize;
            scaler.referenceResolution = new Vector2(1920f, 1080f);
            scaler.screenMatchMode = CanvasScaler.ScreenMatchMode.MatchWidthOrHeight;
            scaler.matchWidthOrHeight = 1f;

            raycaster = cObj.AddComponent<GraphicRaycaster>();
            raycaster.enabled = false;

            safeRoot = CreateStretchGroup("SafeArea", cObj.transform);
            combatGroup = CreateStretchGroup("CombatGroup", safeRoot).gameObject;
            topMenuGroup = CreateStretchGroup("TopMenuGroup", safeRoot).gameObject;
            topItemsGroup = CreateStretchGroup("TopItemsGroup", safeRoot).gameObject;
            pauseEditGroup = CreateStretchGroup("PauseEditGroup", safeRoot).gameObject;
            editorOverlayGroup = CreateStretchGroup("EditorOverlayGroup", safeRoot).gameObject;

            // 1. Virtual Joystick (Bottom-Left)
            var joySpec = layoutStore.GetSpec("JOYSTICK");
            joyHomeAnchored = new Vector2(joySpec.PosX, joySpec.PosY);
            var jbObj = new GameObject("JoystickBase");
            jbObj.transform.SetParent(combatGroup.transform, false);
            joyBase = jbObj.AddComponent<RectTransform>();
            joyBase.anchorMin = new Vector2(joySpec.AnchorX, joySpec.AnchorY);
            joyBase.anchorMax = new Vector2(joySpec.AnchorX, joySpec.AnchorY);
            joyBase.pivot = new Vector2(0.5f, 0.5f);
            joyBase.sizeDelta = new Vector2(joySpec.Width, joySpec.Height);
            joyBase.anchoredPosition = joyHomeAnchored;
            joyBaseImg = jbObj.AddComponent<Image>();
            joyBaseImg.sprite = circleSprite;
            joyBaseImg.color = ColIdle;
            joyBaseImg.raycastTarget = false;

            var jkObj = new GameObject("JoystickKnob");
            jkObj.transform.SetParent(joyBase, false);
            joyKnob = jkObj.AddComponent<RectTransform>();
            joyKnob.anchorMin = new Vector2(0.5f, 0.5f);
            joyKnob.anchorMax = new Vector2(0.5f, 0.5f);
            joyKnob.pivot = new Vector2(0.5f, 0.5f);
            joyKnob.sizeDelta = new Vector2(104f, 104f);
            joyKnob.anchoredPosition = Vector2.zero;
            joyKnobImg = jkObj.AddComponent<Image>();
            joyKnobImg.sprite = knobSprite;
            joyKnobImg.color = new Color(1f, 1f, 1f, 0.65f);
            joyKnobImg.raycastTarget = false;

            // 2. Top-Left: MENU (ESC) & ITEMS (TAB) with sprites
            AddButtonViewFromStore(topMenuGroup.transform, "MENU", "", isCircle: false, ColIdle, ColActive, menuSprite, SkillSlot.None, false);
            viewItems = AddButtonViewFromStore(topItemsGroup.transform, "ITEMS", "", isCircle: false, ColIdle, ColActive, itemsSprite, SkillSlot.None, false);

            // 3. Relocated Right-Side RUN / SPRINT button (green running icon)
            viewSprint = AddButtonViewFromStore(combatGroup.transform, "RUN", "", isCircle: true, ColIdle, ColActive, runSprite, SkillSlot.None, false);

            // 4. Right-Side Thumb Arc: Live HUD Skill Icons (M1, M2, SHIFT, ULT, EQ) + Sprite Action Buttons (JUMP, USE)
            viewShoot = AddButtonViewFromStore(combatGroup.transform, "SHOOT", "M1", isCircle: true, ColShootIdle, ColShootActive, null, SkillSlot.Primary, false);
            AddButtonViewFromStore(combatGroup.transform, "JUMP", "", isCircle: true, ColIdle, ColActive, jumpSprite, SkillSlot.None, false);
            viewUlt = AddButtonViewFromStore(combatGroup.transform, "ULT", "R", isCircle: true, ColIdle, ColActive, null, SkillSlot.Special, false);
            viewM2 = AddButtonViewFromStore(combatGroup.transform, "M2", "SEC", isCircle: true, ColIdle, ColActive, null, SkillSlot.Secondary, false);
            viewShift = AddButtonViewFromStore(combatGroup.transform, "SHIFT", "UTIL", isCircle: true, ColIdle, ColActive, null, SkillSlot.Utility, false);
            viewEq = AddButtonViewFromStore(combatGroup.transform, "EQ", "Q", isCircle: true, ColIdle, ColActive, null, SkillSlot.None, true);
            viewUse = AddButtonViewFromStore(combatGroup.transform, "USE", "", isCircle: true, ColUseIdle, ColUseActive, interactSprite, SkillSlot.None, false);
            SetBtnActive(viewEq, false);
            SetBtnActive(viewUse, false);

            // 5. Esc/Pause-Menu Layout Editor Entry Button
            btnEditLayoutRect = BuildUiButton(
                pauseEditGroup.transform, "Btn_EDIT_LAYOUT", "EDIT LAYOUT",
                new Vector2(1f, 1f), new Vector2(-135f, -44f), new Vector2(210f, 56f),
                ColEditorIdle, raycastTarget: true, out btnEditLayoutImg,
                onClickMouseOnly: () => { if (!isEditingLayout) EnterLayoutEditor(); });

            // 6. Full-screen Layout Editor Overlay (backdrop blocks PauseScreen underneath)
            var backdropObj = new GameObject("EditorBackdrop");
            backdropObj.transform.SetParent(editorOverlayGroup.transform, false);
            var bdRect = backdropObj.AddComponent<RectTransform>();
            bdRect.anchorMin = Vector2.zero;
            bdRect.anchorMax = Vector2.one;
            bdRect.offsetMin = Vector2.zero;
            bdRect.offsetMax = Vector2.zero;
            var bdImg = backdropObj.AddComponent<Image>();
            bdImg.color = new Color(0f, 0f, 0f, 0.55f);
            bdImg.raycastTarget = true;

            var hintObj = new GameObject("EditorHint");
            hintObj.transform.SetParent(editorOverlayGroup.transform, false);
            var hintRt = hintObj.AddComponent<RectTransform>();
            hintRt.anchorMin = new Vector2(0.5f, 1f);
            hintRt.anchorMax = new Vector2(0.5f, 1f);
            hintRt.pivot = new Vector2(0.5f, 0.5f);
            hintRt.sizeDelta = new Vector2(560f, 36f);
            hintRt.anchoredPosition = new Vector2(0f, -30f);
            var hintTxt = hintObj.AddComponent<Text>();
            hintTxt.font = uiFont;
            hintTxt.text = "Drag controls to rearrange";
            hintTxt.fontSize = 22;
            hintTxt.fontStyle = FontStyle.Bold;
            hintTxt.alignment = TextAnchor.MiddleCenter;
            hintTxt.color = ColText;
            hintTxt.raycastTarget = false;
            var hintShadow = hintObj.AddComponent<Shadow>();
            hintShadow.effectColor = new Color(0f, 0f, 0f, 0.9f);
            hintShadow.effectDistance = new Vector2(1.5f, -1.5f);

            btnSaveRect = BuildUiButton(
                editorOverlayGroup.transform, "Btn_SAVE_LAYOUT", "SAVE",
                new Vector2(0.5f, 1f), new Vector2(-160f, -82f), new Vector2(142f, 52f),
                ColEditorSave, raycastTarget: true, out _,
                onClickMouseOnly: SaveLayoutEdits);

            btnResetRect = BuildUiButton(
                editorOverlayGroup.transform, "Btn_RESET_LAYOUT", "RESET",
                new Vector2(0.5f, 1f), new Vector2(0f, -82f), new Vector2(142f, 52f),
                ColEditorReset, raycastTarget: true, out _,
                onClickMouseOnly: ResetLayoutEdits);

            btnCancelRect = BuildUiButton(
                editorOverlayGroup.transform, "Btn_CANCEL_LAYOUT", "CANCEL",
                new Vector2(0.5f, 1f), new Vector2(160f, -82f), new Vector2(142f, 52f),
                ColEditorCancel, raycastTarget: true, out _,
                onClickMouseOnly: CancelLayoutEdits);

            pauseEditGroup.SetActive(false);
            editorOverlayGroup.SetActive(false);

            ApplySafeArea();
            canvas.gameObject.SetActive(false);
        }

        TouchBtnView AddButtonViewFromStore(
            Transform parent,
            string id,
            string sub,
            bool isCircle,
            Color idleCol,
            Color actCol,
            Sprite staticIcon,
            SkillSlot skillSlot,
            bool isEquipment)
        {
            bool isHudSlot = skillSlot != SkillSlot.None || isEquipment;
            var spec = layoutStore.GetSpec(id);
            var obj = new GameObject("Btn_" + id);
            obj.transform.SetParent(parent, false);
            var rt = obj.AddComponent<RectTransform>();
            rt.anchorMin = new Vector2(spec.AnchorX, spec.AnchorY);
            rt.anchorMax = new Vector2(spec.AnchorX, spec.AnchorY);
            rt.pivot = new Vector2(0.5f, 0.5f);
            rt.sizeDelta = new Vector2(spec.Width, spec.Height);
            rt.anchoredPosition = new Vector2(spec.PosX, spec.PosY);

            var img = obj.AddComponent<Image>();
            img.sprite = isHudSlot ? roundedSquareSprite : (isCircle ? circleSprite : pillSprite);
            img.color = idleCol;
            img.raycastTarget = false;

            Image iconImg = null;
            Image cooldownFillImg = null;
            Text cooldownText = null;
            Text stockText = null;
            Text fallbackLabel = null;

            if (isHudSlot)
            {
                float d = Mathf.Max(spec.Width, spec.Height);
                float pad = d >= 150f ? 11f : 9f;

                // Live HUD Skill/Equipment Icon
                var iconObj = new GameObject("Icon");
                iconObj.transform.SetParent(obj.transform, false);
                var irt = iconObj.AddComponent<RectTransform>();
                irt.anchorMin = Vector2.zero;
                irt.anchorMax = Vector2.one;
                irt.offsetMin = new Vector2(pad, pad);
                irt.offsetMax = new Vector2(-pad, -pad);
                iconImg = iconObj.AddComponent<Image>();
                iconImg.preserveAspect = true;
                iconImg.color = ColIconReady;
                iconImg.raycastTarget = false;
                iconImg.enabled = false;

                // Vertical Cooldown Fill Overlay (matches RoR2 HUD)
                var cdObj = new GameObject("CooldownFill");
                cdObj.transform.SetParent(obj.transform, false);
                var cdrt = cdObj.AddComponent<RectTransform>();
                cdrt.anchorMin = Vector2.zero;
                cdrt.anchorMax = Vector2.one;
                cdrt.offsetMin = new Vector2(pad, pad);
                cdrt.offsetMax = new Vector2(-pad, -pad);
                cooldownFillImg = cdObj.AddComponent<Image>();
                cooldownFillImg.sprite = whiteSprite;
                cooldownFillImg.type = Image.Type.Filled;
                cooldownFillImg.fillMethod = Image.FillMethod.Vertical;
                cooldownFillImg.fillOrigin = (int)Image.OriginVertical.Bottom;
                cooldownFillImg.fillAmount = 0f;
                cooldownFillImg.color = ColCooldownOverlay;
                cooldownFillImg.raycastTarget = false;
                cooldownFillImg.enabled = false;

                // Centered Cooldown Seconds Text
                var cdtObj = new GameObject("CooldownText");
                cdtObj.transform.SetParent(obj.transform, false);
                var cdtrt = cdtObj.AddComponent<RectTransform>();
                cdtrt.anchorMin = Vector2.zero;
                cdtrt.anchorMax = Vector2.one;
                cdtrt.offsetMin = Vector2.zero;
                cdtrt.offsetMax = Vector2.zero;
                cooldownText = cdtObj.AddComponent<Text>();
                cooldownText.font = uiFont;
                cooldownText.text = string.Empty;
                cooldownText.fontSize = d >= 150f ? 42 : 34;
                cooldownText.fontStyle = FontStyle.Bold;
                cooldownText.alignment = TextAnchor.MiddleCenter;
                cooldownText.color = Color.white;
                cooldownText.raycastTarget = false;
                cooldownText.enabled = false;
                var cdShadow = cdtObj.AddComponent<Shadow>();
                cdShadow.effectColor = new Color(0f, 0f, 0f, 0.95f);
                cdShadow.effectDistance = new Vector2(2f, -2f);

                // Top-Right Stock / Charges Badge
                var stObj = new GameObject("StockText");
                stObj.transform.SetParent(obj.transform, false);
                var strt = stObj.AddComponent<RectTransform>();
                strt.anchorMin = new Vector2(1f, 1f);
                strt.anchorMax = new Vector2(1f, 1f);
                strt.pivot = new Vector2(1f, 1f);
                strt.sizeDelta = new Vector2(44f, 30f);
                strt.anchoredPosition = new Vector2(-pad - 2f, -pad + 2f);
                stockText = stObj.AddComponent<Text>();
                stockText.font = uiFont;
                stockText.text = string.Empty;
                stockText.fontSize = d >= 150f ? 24 : 20;
                stockText.fontStyle = FontStyle.Bold;
                stockText.alignment = TextAnchor.UpperRight;
                stockText.color = Color.white;
                stockText.raycastTarget = false;
                stockText.enabled = false;
                var stShadow = stObj.AddComponent<Shadow>();
                stShadow.effectColor = new Color(0f, 0f, 0f, 0.95f);
                stShadow.effectDistance = new Vector2(1.5f, -1.5f);

                // Fallback label (shown when Equipment slot is empty or before body spawns)
                fallbackLabel = CreateLabels(obj.transform, id, sub, d >= 150f ? 26 : 20, d >= 150f ? 16 : 13);
            }
            else if (isCircle && staticIcon != null)
            {
                float d = Mathf.Max(spec.Width, spec.Height);
                float pad = d * 0.20f;
                var iconObj = new GameObject("Icon");
                iconObj.transform.SetParent(obj.transform, false);
                var irt = iconObj.AddComponent<RectTransform>();
                irt.anchorMin = Vector2.zero;
                irt.anchorMax = Vector2.one;
                irt.offsetMin = new Vector2(pad, pad);
                irt.offsetMax = new Vector2(-pad, -pad);
                iconImg = iconObj.AddComponent<Image>();
                iconImg.sprite = staticIcon;
                iconImg.preserveAspect = true;
                if (string.Equals(id, "RUN", StringComparison.Ordinal))
                    iconImg.color = ColRunIconIdle;
                else if (string.Equals(id, "USE", StringComparison.Ordinal))
                    iconImg.color = ColUseIconIdle;
                else
                    iconImg.color = ColIconReady;
                iconImg.raycastTarget = false;
            }
            else if (!isCircle && staticIcon != null)
            {
                // Top-left pill button (MENU / ITEMS): icon on left + concise text on right
                var iconObj = new GameObject("Icon");
                iconObj.transform.SetParent(obj.transform, false);
                var irt = iconObj.AddComponent<RectTransform>();
                irt.anchorMin = new Vector2(0f, 0.5f);
                irt.anchorMax = new Vector2(0f, 0.5f);
                irt.pivot = new Vector2(0.5f, 0.5f);
                irt.sizeDelta = new Vector2(30f, 30f);
                irt.anchoredPosition = new Vector2(28f, 0f);
                iconImg = iconObj.AddComponent<Image>();
                iconImg.sprite = staticIcon;
                iconImg.preserveAspect = true;
                iconImg.color = ColIconReady;
                iconImg.raycastTarget = false;

                var lbl = CreateLabels(obj.transform, id, "", 19, 0);
                var lrt = lbl.rectTransform;
                lrt.offsetMin = new Vector2(36f, 0f);
                lrt.offsetMax = new Vector2(-8f, 0f);
            }
            else
            {
                string text = string.IsNullOrEmpty(sub) ? id : $"{id} ({sub})";
                fallbackLabel = CreateLabels(obj.transform, text, "", 19, 0);
            }

            var view = new TouchBtnView
            {
                id = id,
                isCircle = isCircle,
                rect = rt,
                bg = img,
                iconImg = iconImg,
                cooldownFillImg = cooldownFillImg,
                cooldownText = cooldownText,
                stockText = stockText,
                fallbackLabel = fallbackLabel,
                idleColor = idleCol,
                activeColor = actCol,
                state = engine.GetButton(id),
                skillSlot = skillSlot,
                isEquipment = isEquipment,
                lastIconSprite = staticIcon,
                lastIconVisible = staticIcon != null,
                lastFallbackVisible = fallbackLabel != null
            };
            btnViews.Add(view);
            btnViewsById[id] = view;
            return view;
        }

        RectTransform BuildUiButton(
            Transform parent,
            string objName,
            string label,
            Vector2 anchor,
            Vector2 pos,
            Vector2 size,
            Color bgColor,
            bool raycastTarget,
            out Image imgOut,
            Action onClickMouseOnly)
        {
            var obj = new GameObject(objName);
            obj.transform.SetParent(parent, false);
            var rt = obj.AddComponent<RectTransform>();
            rt.anchorMin = anchor;
            rt.anchorMax = anchor;
            rt.pivot = new Vector2(0.5f, 0.5f);
            rt.sizeDelta = size;
            rt.anchoredPosition = pos;

            var img = obj.AddComponent<Image>();
            img.sprite = pillSprite;
            img.color = bgColor;
            img.raycastTarget = raycastTarget;
            imgOut = img;

            CreateLabels(obj.transform, label, "", 20, 0);

            var uiBtn = obj.AddComponent<Button>();
            uiBtn.targetGraphic = img;
            uiBtn.transition = Selectable.Transition.None;
            if (onClickMouseOnly != null)
            {
                uiBtn.onClick.AddListener(() =>
                {
                    if (Input.touchCount == 0) onClickMouseOnly();
                });
            }

            return rt;
        }

        Text CreateLabels(Transform parent, string main, string sub, int mainSize, int subSize)
        {
            var tObj = new GameObject("Label");
            tObj.transform.SetParent(parent, false);
            var rt = tObj.AddComponent<RectTransform>();
            rt.anchorMin = Vector2.zero;
            rt.anchorMax = Vector2.one;
            rt.offsetMin = Vector2.zero;
            rt.offsetMax = Vector2.zero;

            var t = tObj.AddComponent<Text>();
            t.font = uiFont;
            t.text = string.IsNullOrEmpty(sub) ? main : main + "\n<size=" + subSize + "><color=#D0DCE8CC>" + sub + "</color></size>";
            t.fontSize = mainSize;
            t.fontStyle = FontStyle.Bold;
            t.alignment = TextAnchor.MiddleCenter;
            t.color = ColText;
            t.supportRichText = true;
            t.raycastTarget = false;
            t.horizontalOverflow = HorizontalWrapMode.Overflow;
            t.verticalOverflow = VerticalWrapMode.Overflow;

            var shadow = tObj.AddComponent<Shadow>();
            shadow.effectColor = new Color(0f, 0f, 0f, 0.85f);
            shadow.effectDistance = new Vector2(1.5f, -1.5f);
            return t;
        }

        void ApplySafeArea()
        {
            var sa = Screen.safeArea;
            if (sa == lastSafeArea && Screen.width == lastW && Screen.height == lastH) return;
            lastSafeArea = sa;
            lastW = Screen.width;
            lastH = Screen.height;
            if (Screen.width <= 0 || Screen.height <= 0) return;

            safeRoot.anchorMin = new Vector2(sa.xMin / Screen.width, sa.yMin / Screen.height);
            safeRoot.anchorMax = new Vector2(sa.xMax / Screen.width, sa.yMax / Screen.height);
            safeRoot.offsetMin = Vector2.zero;
            safeRoot.offsetMax = Vector2.zero;

            if (layoutStore != null && safeRoot.rect.width > 1f && safeRoot.rect.height > 1f)
            {
                layoutStore.ClampAllCommittedToBounds(safeRoot.rect.width, safeRoot.rect.height);
                ApplyLayoutToUI();
            }
        }

        void ApplyLayoutToUI()
        {
            if (layoutStore != null && safeRoot != null && safeRoot.rect.width > 1f && safeRoot.rect.height > 1f)
            {
                layoutStore.ClampAllCommittedToBounds(safeRoot.rect.width, safeRoot.rect.height);
            }
            var joySpec = layoutStore.GetSpec("JOYSTICK");
            if (joySpec != null && joyBase != null)
            {
                joyHomeAnchored = new Vector2(joySpec.PosX, joySpec.PosY);
                joyBase.anchorMin = new Vector2(joySpec.AnchorX, joySpec.AnchorY);
                joyBase.anchorMax = new Vector2(joySpec.AnchorX, joySpec.AnchorY);
                joyBase.anchoredPosition = joyHomeAnchored;
            }

            for (int i = 0; i < btnViews.Count; i++)
            {
                var v = btnViews[i];
                var spec = layoutStore.GetSpec(v.id);
                if (spec == null || v.rect == null) continue;
                v.rect.anchorMin = new Vector2(spec.AnchorX, spec.AnchorY);
                v.rect.anchorMax = new Vector2(spec.AnchorX, spec.AnchorY);
                v.rect.anchoredPosition = new Vector2(spec.PosX, spec.PosY);
            }
        }

        void EnterLayoutEditor()
        {
            if (isEditingLayout) return;
            ClearAllInputs();
            layoutStore.BeginEdit();
            isEditingLayout = true;
            dragFingerId = -1;
            dragControlId = null;
            ApplyLayoutToUI();
        }

        void SaveLayoutEdits()
        {
            dragFingerId = -1;
            dragControlId = null;
            layoutStore.SaveEdit();
            isEditingLayout = false;
            ApplyLayoutToUI();
        }

        void ResetLayoutEdits()
        {
            dragFingerId = -1;
            dragControlId = null;
            layoutStore.ResetToDefaults();
            ApplyLayoutToUI();
        }

        void CancelLayoutEdits()
        {
            dragFingerId = -1;
            dragControlId = null;
            layoutStore.CancelEdit();
            isEditingLayout = false;
            ApplyLayoutToUI();
        }

        void ClearAllInputs()
        {
            engine.ClearCombatInputs();
            dragFingerId = -1;
            dragControlId = null;
            SyncVisualsFromEngine(Time.unscaledTime);
        }

        static bool HitTestRect(RectTransform rect, bool isCircle, Vector2 screenPos)
        {
            if (rect == null || !rect.gameObject.activeInHierarchy) return false;
            if (!RectTransformUtility.ScreenPointToLocalPointInRectangle(rect, screenPos, null, out var local))
                return false;
            var r = rect.rect;
            if (isCircle)
            {
                float rad = Mathf.Max(r.width, r.height) * 0.56f;
                return local.sqrMagnitude <= rad * rad;
            }
            return local.x >= r.xMin - 8f && local.x <= r.xMax + 8f &&
                   local.y >= r.yMin - 8f && local.y <= r.yMax + 8f;
        }

        void FillTouchBuffer()
        {
            touchBuffer.Clear();
            int count = Input.touchCount;
            for (int i = 0; i < count; i++)
            {
                var t = Input.GetTouch(i);
                TouchPhaseKind phase;
                switch (t.phase)
                {
                    case TouchPhase.Began: phase = TouchPhaseKind.Began; break;
                    case TouchPhase.Moved: phase = TouchPhaseKind.Moved; break;
                    case TouchPhase.Stationary: phase = TouchPhaseKind.Stationary; break;
                    case TouchPhase.Ended: phase = TouchPhaseKind.Ended; break;
                    default: phase = TouchPhaseKind.Canceled; break;
                }
                touchBuffer.Add(new TouchSample(
                    t.fingerId,
                    phase,
                    new TouchVec2(t.position.x, t.position.y),
                    new TouchVec2(t.deltaPosition.x, t.deltaPosition.y)));
            }
        }

        void ProcessPauseMenuTouches()
        {
            for (int i = 0; i < touchBuffer.Count; i++)
            {
                var t = touchBuffer[i];
                if (t.Phase == TouchPhaseKind.Began &&
                    HitTestRect(btnEditLayoutRect, isCircle: false, new Vector2(t.Position.x, t.Position.y)))
                {
                    EnterLayoutEditor();
                    break;
                }
            }
        }

        void ProcessLayoutEditorTouches()
        {
            // Active-touch reconciliation for dragFingerId
            if (dragFingerId != -1)
            {
                bool active = false;
                for (int i = 0; i < touchBuffer.Count; i++)
                {
                    var t = touchBuffer[i];
                    if (t.FingerId == dragFingerId &&
                        t.Phase != TouchPhaseKind.Ended &&
                        t.Phase != TouchPhaseKind.Canceled)
                    {
                        active = true;
                        break;
                    }
                }
                if (!active)
                {
                    dragFingerId = -1;
                    dragControlId = null;
                }
            }

            var sr = safeRoot.rect;
            float safeW = sr.width > 1f ? sr.width : 1920f;
            float safeH = sr.height > 1f ? sr.height : 1080f;

            for (int i = 0; i < touchBuffer.Count; i++)
            {
                var t = touchBuffer[i];
                Vector2 screenPos = new Vector2(t.Position.x, t.Position.y);

                if (t.Phase == TouchPhaseKind.Began)
                {
                    // Check editor toolbar buttons first
                    if (HitTestRect(btnSaveRect, isCircle: false, screenPos))
                    {
                        SaveLayoutEdits();
                        return;
                    }
                    if (HitTestRect(btnResetRect, isCircle: false, screenPos))
                    {
                        ResetLayoutEdits();
                        return;
                    }
                    if (HitTestRect(btnCancelRect, isCircle: false, screenPos))
                    {
                        CancelLayoutEdits();
                        return;
                    }

                    if (dragFingerId != -1) continue;

                    // Hit-test draggable controls
                    string hitId = null;
                    for (int b = btnViews.Count - 1; b >= 0; b--)
                    {
                        var v = btnViews[b];
                        if (HitTestRect(v.rect, v.isCircle, screenPos))
                        {
                            hitId = v.id;
                            break;
                        }
                    }

                    if (hitId == null && HitTestRect(joyBase, isCircle: true, screenPos))
                    {
                        hitId = "JOYSTICK";
                    }

                    if (hitId != null &&
                        RectTransformUtility.ScreenPointToLocalPointInRectangle(safeRoot, screenPos, null, out var lp))
                    {
                        var spec = layoutStore.GetSpec(hitId);
                        if (spec != null)
                        {
                            TouchLayoutStore.ComputeCenterInSafeRoot(spec, safeW, safeH, out var cx, out var cy);
                            Vector2 touchSafePos = lp - sr.min;
                            dragFingerId = t.FingerId;
                            dragControlId = hitId;
                            dragOffsetSafe = new Vector2(cx - touchSafePos.x, cy - touchSafePos.y);
                        }
                    }
                }
                else if ((t.Phase == TouchPhaseKind.Moved || t.Phase == TouchPhaseKind.Stationary) &&
                         t.FingerId == dragFingerId &&
                         !string.IsNullOrEmpty(dragControlId))
                {
                    if (RectTransformUtility.ScreenPointToLocalPointInRectangle(safeRoot, screenPos, null, out var lp))
                    {
                        var spec = layoutStore.GetSpec(dragControlId);
                        if (spec != null)
                        {
                            Vector2 touchSafePos = lp - sr.min;
                            Vector2 targetCenter = touchSafePos + dragOffsetSafe;
                            float anchorPosX = targetCenter.x - spec.AnchorX * safeW;
                            float anchorPosY = targetCenter.y - spec.AnchorY * safeH;
                            layoutStore.SetClampedDraftPosition(dragControlId, anchorPosX, anchorPosY, safeW, safeH);
                            ApplyLayoutToUI();
                        }
                    }
                }
                else if ((t.Phase == TouchPhaseKind.Ended || t.Phase == TouchPhaseKind.Canceled) &&
                         t.FingerId == dragFingerId)
                {
                    dragFingerId = -1;
                    dragControlId = null;
                }
            }
        }

        void SyncEditorVisuals()
        {
            if (joyBaseImg != null)
                joyBaseImg.color = string.Equals(dragControlId, "JOYSTICK", StringComparison.Ordinal) ? ColEditorDrag : ColEditorIdle;
            if (joyKnob != null)
                joyKnob.anchoredPosition = Vector2.zero;
            if (joyKnobImg != null)
                joyKnobImg.color = new Color(1f, 1f, 1f, 0.72f);

            for (int i = 0; i < btnViews.Count; i++)
            {
                var v = btnViews[i];
                SetBtnActive(v, true);
                bool dragging = string.Equals(dragControlId, v.id, StringComparison.Ordinal);
                v.bg.color = dragging ? ColEditorDrag : ColEditorIdle;
            }
        }

        static void SetBtnActive(TouchBtnView v, bool active)
        {
            if (v == null || v.rect == null) return;
            if (v.lastObjActive != active)
            {
                v.lastObjActive = active;
                v.rect.gameObject.SetActive(active);
                if (!active && v.state != null)
                {
                    v.state.FingerId = -1;
                }
            }
        }

        static void SetGraphicColorIfChanged(Graphic g, Color c)
        {
            if (g != null && g.color != c) g.color = c;
        }

        static void SetAnchoredPosIfChanged(RectTransform rt, Vector2 pos)
        {
            if (rt != null && (rt.anchoredPosition - pos).sqrMagnitude > 0.0001f)
                rt.anchoredPosition = pos;
        }

        void SyncVisualsFromEngine(float unscaledTime)
        {
            if (joyBase != null && engine.JoyFingerId == -1)
                SetAnchoredPosIfChanged(joyBase, joyHomeAnchored);
            if (joyKnob != null)
                SetAnchoredPosIfChanged(joyKnob, new Vector2(engine.JoyKnobOffset.x, engine.JoyKnobOffset.y));
            SetGraphicColorIfChanged(joyBaseImg, engine.JoyFingerId != -1 ? ColJoyBaseActive : ColIdle);
            SetGraphicColorIfChanged(joyKnobImg, engine.JoyFingerId != -1 ? ColJoyKnobActive : ColJoyKnobIdle);

            for (int i = 0; i < btnViews.Count; i++)
            {
                var v = btnViews[i];
                bool pressed = v.state != null && v.state.IsVisuallyPressed(unscaledTime);
                Color target;
                if (v == viewItems)
                    target = (engine.TabToggled || pressed) ? v.activeColor : v.idleColor;
                else if (v == viewSprint)
                {
                    target = pressed ? v.activeColor : (engine.IsCurrentlySprinting ? ColSprintOn : v.idleColor);
                    SetGraphicColorIfChanged(v.iconImg, (engine.IsCurrentlySprinting || pressed) ? ColRunIconActive : ColRunIconIdle);
                }
                else if (v == viewUse)
                {
                    target = pressed ? v.activeColor : v.idleColor;
                    SetGraphicColorIfChanged(v.iconImg, pressed ? ColUseIconActive : ColUseIconIdle);
                }
                else
                    target = pressed ? v.activeColor : v.idleColor;
                SetGraphicColorIfChanged(v.bg, target);
            }
        }

        void TryAcquireBuiltInHudIcons(HUD hud)
        {
            if (hudIconsScanned) return;
            hudIconsScanned = true;

            try
            {
                if (hud != null)
                {
                    var imgs = hud.GetComponentsInChildren<Image>(true);
                    Sprite foundSprint = null;
                    Sprite foundItems = null;
                    for (int i = 0; i < imgs.Length; i++)
                    {
                        var sp = imgs[i] != null ? imgs[i].sprite : null;
                        if (sp == null) continue;
                        string n = sp.name;
                        if (foundSprint == null && n.IndexOf("SprintIcon", StringComparison.OrdinalIgnoreCase) >= 0)
                            foundSprint = sp;
                        else if (foundItems == null && n.IndexOf("InventoryIcon", StringComparison.OrdinalIgnoreCase) >= 0)
                            foundItems = sp;
                        if (foundSprint != null && foundItems != null) break;
                    }

                    if (foundSprint != null && viewSprint != null && viewSprint.iconImg != null)
                    {
                        runSprite = foundSprint;
                        viewSprint.iconImg.sprite = foundSprint;
                    }
                    if (foundItems != null && viewItems != null && viewItems.iconImg != null)
                    {
                        itemsSprite = foundItems;
                        viewItems.iconImg.sprite = foundItems;
                    }
                }
            }
            catch { }
        }

        void SyncHudIcons(LocalUser lu)
        {
            if (lu == null) return;

            var hudList = HUD.readOnlyInstanceList;
            if (cachedHud == null && hudList != null && hudList.Count > 0)
            {
                for (int i = 0; i < hudList.Count; i++)
                {
                    if (hudList[i] != null)
                    {
                        cachedHud = hudList[i];
                        hudIconsScanned = false;
                        break;
                    }
                }
            }

            if (cachedHud != null && !hudIconsScanned)
                TryAcquireBuiltInHudIcons(cachedHud);

            var body = lu.cachedBody;
            var skillLoc = body != null ? body.skillLocator : null;

            SyncSkillView(viewShoot, SkillSlot.Primary, skillLoc != null ? skillLoc.primary : null);
            SyncSkillView(viewM2, SkillSlot.Secondary, skillLoc != null ? skillLoc.secondary : null);
            SyncSkillView(viewShift, SkillSlot.Utility, skillLoc != null ? skillLoc.utility : null);
            SyncSkillView(viewUlt, SkillSlot.Special, skillLoc != null ? skillLoc.special : null);
            SyncEquipmentView(viewEq, body);
            SyncInteractableVisibility(body);
        }

        void SyncInteractableVisibility(CharacterBody body)
        {
            if (viewUse == null) return;
            bool showUse = false;
            if (cachedHud != null && cachedHud.contextManager != null && cachedHud.contextManager.contextDisplay != null)
            {
                showUse = cachedHud.contextManager.contextDisplay.activeSelf;
            }
            else if (body != null)
            {
                if (cachedDriverBody != body)
                {
                    cachedDriverBody = body;
                    cachedInteractionDriver = body.GetComponent<InteractionDriver>();
                }
                showUse = cachedInteractionDriver != null && cachedInteractionDriver.currentInteractable != null;
            }
            SetBtnActive(viewUse, showUse);
        }

        SkillIcon FindHudSkillIcon(SkillSlot slot)
        {
            if (cachedHud == null || cachedHud.skillIcons == null) return null;
            var arr = cachedHud.skillIcons;
            for (int i = 0; i < arr.Length; i++)
            {
                var si = arr[i];
                if (si != null && si.targetSkillSlot == slot) return si;
            }
            return null;
        }

        void SyncSkillView(TouchBtnView v, SkillSlot slot, GenericSkill fallbackSkill)
        {
            if (v == null) return;
            var hudIcon = FindHudSkillIcon(slot);
            var skill = (hudIcon != null && hudIcon.targetSkill != null) ? hudIcon.targetSkill : fallbackSkill;

            Sprite sp = null;
            if (hudIcon != null && hudIcon.iconImage != null && hudIcon.iconImage.sprite != null)
                sp = hudIcon.iconImage.sprite;
            else if (skill != null)
                sp = skill.icon;

            int stock = skill != null ? skill.stock : 0;
            int maxStock = skill != null ? skill.maxStock : 0;
            float rem = skill != null ? skill.cooldownRemaining : 0f;
            float total = skill != null ? Mathf.Max(0.01f, rem + skill.rechargeStopwatch) : 1f;
            bool ready = skill == null || stock > 0;
            float fill = (!ready && rem > 0f) ? Mathf.Clamp01(rem / total) : 0f;
            int cdInt = (!ready && rem > 0f) ? Mathf.CeilToInt(rem) : 0;
            int stockDisplay = (skill != null && maxStock > 1) ? stock : -1;

            ApplyHudSlotVisuals(v, sp, ready, fill, cdInt, stockDisplay);
        }

        void SyncEquipmentView(TouchBtnView v, CharacterBody body)
        {
            if (v == null) return;
            var eqSlot = body != null ? body.equipmentSlot : null;
            Sprite sp = null;
            float rem = 0f;
            float total = 1f;
            int stock = 0;
            int maxStock = 0;

            bool hasEquip = eqSlot != null && eqSlot.equipmentIndex != EquipmentIndex.None;
            SetBtnActive(v, hasEquip);
            if (!hasEquip)
            {
                lastEqIndex = EquipmentIndex.None;
                eqCooldownPeak = 1f;
                return;
            }

            if (eqSlot.equipmentIndex != lastEqIndex)
            {
                lastEqIndex = eqSlot.equipmentIndex;
                eqCooldownPeak = 1f;
            }
            var def = EquipmentCatalog.GetEquipmentDef(eqSlot.equipmentIndex);
            if (def != null)
            {
                sp = def.pickupIconSprite;
                total = Mathf.Max(0.1f, def.cooldown);
            }
            stock = eqSlot.stock;
            maxStock = eqSlot.maxStock;
            rem = eqSlot.cooldownTimer;
            if (rem > eqCooldownPeak) eqCooldownPeak = rem;
            else if (stock > 0 && rem <= 0f) eqCooldownPeak = total;
            total = Mathf.Max(0.1f, Mathf.Min(total, eqCooldownPeak > 0.1f ? eqCooldownPeak : total));

            bool ready = sp != null && stock > 0;
            float fill = (sp != null && !ready && rem > 0f) ? Mathf.Clamp01(rem / total) : 0f;
            int cdInt = (sp != null && !ready && rem > 0f) ? Mathf.CeilToInt(rem) : 0;
            int stockDisplay = (sp != null && maxStock > 1) ? stock : -1;

            ApplyHudSlotVisuals(v, sp, ready, fill, cdInt, stockDisplay);
        }

        static void ApplyHudSlotVisuals(TouchBtnView v, Sprite sp, bool ready, float fill, int cdInt, int stockDisplay)
        {
            bool hasIcon = sp != null;
            if (v.iconImg != null)
            {
                if (v.lastIconSprite != sp)
                {
                    v.lastIconSprite = sp;
                    v.iconImg.sprite = sp;
                }
                if (v.lastIconVisible != hasIcon)
                {
                    v.lastIconVisible = hasIcon;
                    v.iconImg.enabled = hasIcon;
                }
                if (hasIcon && v.lastReady != ready)
                {
                    v.lastReady = ready;
                    v.iconImg.color = ready ? ColIconReady : ColIconCooldown;
                }
            }

            bool showFallback = !hasIcon;
            if (v.fallbackLabel != null && v.lastFallbackVisible != showFallback)
            {
                v.lastFallbackVisible = showFallback;
                v.fallbackLabel.enabled = showFallback;
            }

            if (v.cooldownFillImg != null)
            {
                int bucket = fill > 0.005f ? Mathf.Clamp(Mathf.RoundToInt(fill * 60f), 1, 60) : 0;
                if (v.lastFillBucket != bucket)
                {
                    v.lastFillBucket = bucket;
                    bool showFill = bucket > 0;
                    if (v.cooldownFillImg.enabled != showFill)
                        v.cooldownFillImg.enabled = showFill;
                    if (showFill)
                        v.cooldownFillImg.fillAmount = bucket / 60f;
                }
            }

            if (v.cooldownText != null && v.lastCooldownInt != cdInt)
            {
                v.lastCooldownInt = cdInt;
                bool showCd = cdInt > 0;
                if (v.cooldownText.enabled != showCd)
                    v.cooldownText.enabled = showCd;
                if (showCd)
                    v.cooldownText.text = FormatSmallInt(cdInt);
            }

            if (v.stockText != null && v.lastStockInt != stockDisplay)
            {
                v.lastStockInt = stockDisplay;
                bool showStock = stockDisplay >= 0;
                if (v.stockText.enabled != showStock)
                    v.stockText.enabled = showStock;
                if (showStock)
                    v.stockText.text = stockDisplay == 0 ? "0" : FormatSmallInt(stockDisplay);
            }
        }

        bool HitTestButtonCallback(string id, TouchVec2 pos)
        {
            if (!btnViewsById.TryGetValue(id, out var v)) return false;
            return HitTestRect(v.rect, v.isCircle, new Vector2(pos.x, pos.y));
        }

        bool HitTestJoystickCallback(TouchVec2 pos)
        {
            return HitTestRect(joyBase, isCircle: true, new Vector2(pos.x, pos.y));
        }

        void OnJoystickBeganCallback(TouchVec2 pos)
        {
            if (RectTransformUtility.ScreenPointToLocalPointInRectangle(safeRoot, new Vector2(pos.x, pos.y), null, out var lp))
            {
                var sr = safeRoot.rect;
                float maxX = Mathf.Max(sr.width * 0.38f, joyHomeAnchored.x);
                float maxY = Mathf.Max(sr.height * 0.62f, joyHomeAnchored.y);
                float x = Mathf.Clamp(lp.x - sr.xMin, 130f, maxX);
                float y = Mathf.Clamp(lp.y - sr.yMin, 130f, maxY);
                joyBase.anchoredPosition = new Vector2(x, y);
            }
        }

        void OnUtilityTappedCallback(string id)
        {
            if (string.Equals(id, "MENU", StringComparison.Ordinal) && Run.instance != null)
            {
                engine.TabToggled = false;
                PauseManager.TogglePauseScreen();
            }
        }

        static bool ComputeCanSprintInDirection(LocalUser lu, TouchVec2 moveAxis)
        {
            float mag = moveAxis.Length;
            if (mag <= 0.0001f) return false;

            if (lu != null && lu.cachedBody != null)
            {
                if ((lu.cachedBody.bodyFlags & CharacterBody.BodyFlags.SprintAnyDirection) != 0)
                    return true;

                if (lu.cachedBody.inputBank != null)
                {
                    Vector3 aim = lu.cachedBody.inputBank.aimDirection;
                    Transform yawSource = lu.cameraRigController != null
                        ? lu.cameraRigController.transform
                        : (Camera.main != null ? Camera.main.transform : null);

                    if (yawSource != null)
                    {
                        Vector3 worldMove = Quaternion.Euler(0f, yawSource.eulerAngles.y, 0f) * new Vector3(moveAxis.x, 0f, moveAxis.y);
                        Vector2 aimXZ = new Vector2(aim.x, aim.z);
                        Vector2 moveXZ = new Vector2(worldMove.x, worldMove.z);
                        if (aimXZ.sqrMagnitude > 0.0001f && moveXZ.sqrMagnitude > 0.0001f)
                            return Vector2.Dot(aimXZ.normalized, moveXZ.normalized) >= 0.5f;
                    }
                }
            }

            return (moveAxis.y / mag) >= 0.5f;
        }

        void Update()
        {
            ApplySafeArea();

            var lu = LocalUserManager.GetFirstLocalUser();
            engine.ActivePlayerId = (lu != null && lu.inputPlayer != null) ? lu.inputPlayer.id : -1;
            bool isCurrentlySprinting = lu != null && lu.cachedBody != null && lu.cachedBody.isSprinting;

            bool inRun = Run.instance != null;
            bool paused = inRun && PauseManager.PauseScreenIsOpen();
            bool cursorVisible = lu != null && lu.eventSystem != null && lu.eventSystem.isCursorVisible;

            // Clear stale UI selection so LocalUser.isUIFocused cannot silently block combat input
            if (inRun && !paused && !isEditingLayout && !cursorVisible && !engine.TabToggled &&
                lu != null && lu.eventSystem != null && lu.eventSystem.currentSelectedGameObject != null)
            {
                lu.eventSystem.SetSelectedGameObject(null);
            }

            if (raycaster != null) raycaster.enabled = inRun && paused;

            bool uiBlocking = cursorVisible || (lu != null && lu.isUIFocused);
            var overlay = TouchOverlayState.Evaluate(inRun, paused, isEditingLayout, uiBlocking, engine.TabToggled);

            if (overlay.CancelUncommittedLayoutEdits)
                CancelLayoutEdits();

            if (canvas.gameObject.activeSelf != overlay.CanvasActive)
                canvas.gameObject.SetActive(overlay.CanvasActive);

            if (!overlay.CanvasActive)
            {
                engine.IsCombatActive = false;
                engine.TabToggled = false;
                ClearAllInputs();
                Input.simulateMouseWithTouches = overlay.SimulateMouseWithTouches;
                return;
            }

            if (combatGroup.activeSelf != overlay.CombatGroupActive)
            {
                combatGroup.SetActive(overlay.CombatGroupActive);
                if (!overlay.CombatGroupActive) ClearAllInputs();
            }
            if (topMenuGroup.activeSelf != overlay.TopMenuGroupActive) topMenuGroup.SetActive(overlay.TopMenuGroupActive);
            if (topItemsGroup.activeSelf != overlay.TopItemsGroupActive) topItemsGroup.SetActive(overlay.TopItemsGroupActive);
            if (pauseEditGroup.activeSelf != overlay.PauseEditGroupActive) pauseEditGroup.SetActive(overlay.PauseEditGroupActive);
            if (editorOverlayGroup.activeSelf != overlay.EditorOverlayGroupActive) editorOverlayGroup.SetActive(overlay.EditorOverlayGroupActive);
            Input.simulateMouseWithTouches = overlay.SimulateMouseWithTouches;

            FillTouchBuffer();

            if (overlay.Mode == TouchOverlayMode.PauseMenu)
            {
                engine.IsCombatActive = false;
                engine.TabToggled = false;
                engine.ClearCombatInputs();
                ProcessPauseMenuTouches();
                return;
            }

            if (overlay.Mode == TouchOverlayMode.LayoutEditor)
            {
                engine.IsCombatActive = false;
                engine.TabToggled = false;
                engine.ClearCombatInputs();
                if (lu != null && lu.eventSystem != null && lu.eventSystem.currentSelectedGameObject != null)
                    lu.eventSystem.SetSelectedGameObject(null);
                ProcessLayoutEditorTouches();
                if (isEditingLayout) SyncEditorVisuals();
                return;
            }

            bool combatActive = overlay.CombatActive;

            engine.ProcessTouches(
                Time.unscaledTime,
                Time.frameCount,
                Screen.width,
                Screen.height,
                canvas.scaleFactor,
                combatActive,
                isCurrentlySprinting,
                touchBuffer,
                hitTestButtonDelegate,
                hitTestJoystickDelegate,
                onJoystickBeganDelegate,
                onUtilityTappedDelegate);

            bool canSprintDir = ComputeCanSprintInDirection(lu, engine.MoveAxis);
            engine.UpdateAutoSprint(Time.unscaledTime, isCurrentlySprinting, canSprintDir);

            SyncHudIcons(lu);
            SyncVisualsFromEngine(Time.unscaledTime);
        }
    }
}
