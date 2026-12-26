using System;
using System.Collections.Generic;

namespace RoR2iOS
{
    public enum TouchPhaseKind
    {
        Began = 0,
        Moved = 1,
        Stationary = 2,
        Ended = 3,
        Canceled = 4
    }

    public struct TouchVec2
    {
        public float x;
        public float y;

        public TouchVec2(float x, float y)
        {
            this.x = x;
            this.y = y;
        }

        public static readonly TouchVec2 Zero = new TouchVec2(0f, 0f);

        public float SqrLength => x * x + y * y;
        public float Length => (float)Math.Sqrt(x * x + y * y);

        public static TouchVec2 operator +(TouchVec2 a, TouchVec2 b) => new TouchVec2(a.x + b.x, a.y + b.y);
        public static TouchVec2 operator -(TouchVec2 a, TouchVec2 b) => new TouchVec2(a.x - b.x, a.y - b.y);
        public static TouchVec2 operator *(TouchVec2 a, float s) => new TouchVec2(a.x * s, a.y * s);
        public static TouchVec2 operator /(TouchVec2 a, float s) => new TouchVec2(a.x / s, a.y / s);

        public static TouchVec2 ClampMagnitude(TouchVec2 v, float maxLength)
        {
            float sqr = v.SqrLength;
            if (sqr > maxLength * maxLength && sqr > 0f)
            {
                float inv = maxLength / (float)Math.Sqrt(sqr);
                return new TouchVec2(v.x * inv, v.y * inv);
            }
            return v;
        }
    }

    public struct TouchSample
    {
        public int FingerId;
        public TouchPhaseKind Phase;
        public TouchVec2 Position;
        public TouchVec2 DeltaPosition;

        public TouchSample(int fingerId, TouchPhaseKind phase, TouchVec2 position, TouchVec2 deltaPosition)
        {
            FingerId = fingerId;
            Phase = phase;
            Position = position;
            DeltaPosition = deltaPosition;
        }
    }

    public sealed class TouchButtonSpec
    {
        public string Id { get; }
        public int ActionId { get; }
        public bool IsCircle { get; }
        public bool AllowAimDrag { get; }
        public bool IsPulse { get; }
        public bool IsTopUtility { get; }

        public TouchButtonSpec(
            string id,
            int actionId,
            bool isCircle,
            bool allowAimDrag,
            bool isPulse,
            bool isTopUtility = false)
        {
            Id = id;
            ActionId = actionId;
            IsCircle = isCircle;
            AllowAimDrag = allowAimDrag;
            IsPulse = isPulse;
            IsTopUtility = isTopUtility;
        }
    }

    public sealed class TouchButtonState
    {
        public TouchButtonSpec Spec { get; }
        public int FingerId { get; set; } = -1;
        public int PendingTapPresses { get; set; }
        public bool FixedReportedDown { get; set; }
        public double LastFixedStepTime { get; set; } = double.MinValue;
        public float UiFlashUntil { get; set; }

        public TouchButtonState(TouchButtonSpec spec)
        {
            Spec = spec;
        }

        public bool IsVisuallyPressed(float unscaledTime)
        {
            return FingerId != -1 || unscaledTime < UiFlashUntil;
        }

        public void RegisterBegan(int fingerId, float unscaledTime, float minTapHold)
        {
            FingerId = fingerId;
            float flashEnd = unscaledTime + minTapHold;
            if (flashEnd > UiFlashUntil) UiFlashUntil = flashEnd;

            if (!Spec.IsPulse)
            {
                if (PendingTapPresses < 2)
                    PendingTapPresses++;
            }
        }

        public void Reset()
        {
            FingerId = -1;
            PendingTapPresses = 0;
            FixedReportedDown = false;
            LastFixedStepTime = double.MinValue;
            UiFlashUntil = 0f;
        }

        public bool StepFixedButton(bool inFixedTimeStep, double fixedStepTime)
        {
            if (!inFixedTimeStep)
                return FingerId != -1 || PendingTapPresses > 0 || FixedReportedDown;

            if (fixedStepTime == LastFixedStepTime)
                return FixedReportedDown;

            LastFixedStepTime = fixedStepTime;

            if (PendingTapPresses > 0)
            {
                if (FixedReportedDown)
                {
                    // Emit one FixedUpdate false tick so RoR2 ButtonState.PushState(false)
                    // clears hasPressBeenClaimed on mustKeyPress skills (e.g. M2).
                    FixedReportedDown = false;
                }
                else
                {
                    PendingTapPresses--;
                    FixedReportedDown = true;
                }
            }
            else
            {
                FixedReportedDown = (FingerId != -1);
            }

            return FixedReportedDown;
        }
    }

    public sealed class TouchInputEngine
    {
        public const int ACT_MOVE_X = 0;
        public const int ACT_MOVE_Y = 1;
        public const int ACT_AIM_MOUSE_X = 2;
        public const int ACT_AIM_MOUSE_Y = 3;
        public const int ACT_JUMP = 4;
        public const int ACT_INTERACT = 5;
        public const int ACT_EQUIPMENT = 6;
        public const int ACT_PRIMARY = 7;
        public const int ACT_SECONDARY = 8;
        public const int ACT_UTILITY = 9;
        public const int ACT_SPECIAL = 10;
        public const int ACT_SPRINT = 18;

        public const float MinTapHold = 0.08f;
        public const float LookScale = 1400f;
        public const float JoyRadius = 115f;
        public const float AutoSprintThreshold = 0.5f;
        public const float AutoSprintRetryCooldown = 0.12f;

        readonly List<TouchButtonState> buttons = new List<TouchButtonState>();
        readonly Dictionary<string, TouchButtonState> buttonsById = new Dictionary<string, TouchButtonState>(StringComparer.Ordinal);
        readonly HashSet<int> activeTouchIds = new HashSet<int>();

        public int ActivePlayerId { get; set; } = -1;
        public bool IsCombatActive { get; set; }
        public bool TabToggled { get; set; }
        public int TabDownFrame { get; set; } = -10;

        public int JoyFingerId { get; private set; } = -1;
        public TouchVec2 JoyOriginScreen { get; private set; }
        public TouchVec2 MoveAxis { get; private set; }
        public TouchVec2 JoyKnobOffset { get; private set; }

        public int LookFingerId { get; private set; } = -1;
        public TouchVec2 LookDeltaAxis { get; private set; }

        public bool SprintPulsePending { get; private set; }
        public bool ManualSprintSuppressed { get; private set; }
        public float NextAutoSprintRetryTime { get; private set; }
        public bool IsCurrentlySprinting { get; private set; }

        public IReadOnlyList<TouchButtonState> Buttons => buttons;

        public TouchButtonState RegisterButton(TouchButtonSpec spec)
        {
            if (spec == null) throw new ArgumentNullException(nameof(spec));
            var state = new TouchButtonState(spec);
            buttons.Add(state);
            buttonsById[spec.Id] = state;
            return state;
        }

        public TouchButtonState GetButton(string id)
        {
            if (string.IsNullOrEmpty(id)) return null;
            return buttonsById.TryGetValue(id, out var b) ? b : null;
        }

        public static TouchInputEngine CreateDefault()
        {
            var engine = new TouchInputEngine();
            engine.RegisterButton(new TouchButtonSpec("MENU",  -1,            false, false, true,  isTopUtility: true));
            engine.RegisterButton(new TouchButtonSpec("ITEMS", -1,            false, false, true,  isTopUtility: true));
            engine.RegisterButton(new TouchButtonSpec("RUN",   ACT_SPRINT,    true,  false, true));
            engine.RegisterButton(new TouchButtonSpec("SHOOT", ACT_PRIMARY,   true,  true,  false));
            engine.RegisterButton(new TouchButtonSpec("JUMP",  ACT_JUMP,      true,  false, false));
            engine.RegisterButton(new TouchButtonSpec("ULT",   ACT_SPECIAL,   true,  false, false));
            engine.RegisterButton(new TouchButtonSpec("M2",    ACT_SECONDARY, true,  true,  false));
            engine.RegisterButton(new TouchButtonSpec("SHIFT", ACT_UTILITY,   true,  false, false));
            engine.RegisterButton(new TouchButtonSpec("EQ",    ACT_EQUIPMENT, true,  false, false));
            engine.RegisterButton(new TouchButtonSpec("USE",   ACT_INTERACT,  true,  false, false));
            return engine;
        }

        public void ClearCombatInputs()
        {
            JoyFingerId = -1;
            LookFingerId = -1;
            MoveAxis = TouchVec2.Zero;
            JoyKnobOffset = TouchVec2.Zero;
            LookDeltaAxis = TouchVec2.Zero;
            SprintPulsePending = false;
            ManualSprintSuppressed = false;
            NextAutoSprintRetryTime = 0f;

            for (int i = 0; i < buttons.Count; i++)
            {
                var b = buttons[i];
                if (!b.Spec.IsTopUtility)
                    b.Reset();
            }
        }

        public void ReconcileActiveTouches(IReadOnlyList<TouchSample> touches)
        {
            activeTouchIds.Clear();
            if (touches != null)
            {
                for (int i = 0; i < touches.Count; i++)
                {
                    var t = touches[i];
                    if (t.Phase != TouchPhaseKind.Ended && t.Phase != TouchPhaseKind.Canceled)
                        activeTouchIds.Add(t.FingerId);
                }
            }

            if (JoyFingerId != -1 && !activeTouchIds.Contains(JoyFingerId))
            {
                JoyFingerId = -1;
                MoveAxis = TouchVec2.Zero;
                JoyKnobOffset = TouchVec2.Zero;
            }

            if (LookFingerId != -1 && !activeTouchIds.Contains(LookFingerId))
            {
                LookFingerId = -1;
            }

            for (int i = 0; i < buttons.Count; i++)
            {
                var b = buttons[i];
                if (b.FingerId != -1 && !activeTouchIds.Contains(b.FingerId))
                    b.FingerId = -1;
            }
        }

        public void ProcessTouches(
            float unscaledTime,
            int frameCount,
            int screenWidth,
            int screenHeight,
            float canvasScaleFactor,
            bool combatActive,
            bool isCurrentlySprinting,
            IReadOnlyList<TouchSample> touches,
            Func<string, TouchVec2, bool> hitTestButton,
            Func<TouchVec2, bool> hitTestJoystick = null,
            Action<TouchVec2> onJoystickBegan = null,
            Action<string> onUtilityTapped = null)
        {
            IsCombatActive = combatActive;
            IsCurrentlySprinting = isCurrentlySprinting;
            LookDeltaAxis = TouchVec2.Zero;

            ReconcileActiveTouches(touches);

            TouchVec2 rawLookPx = TouchVec2.Zero;
            float safeScale = canvasScaleFactor > 0.01f ? canvasScaleFactor : 1f;

            if (touches != null)
            {
                for (int i = 0; i < touches.Count; i++)
                {
                    var t = touches[i];
                    int fid = t.FingerId;

                    if (t.Phase == TouchPhaseKind.Began)
                    {
                        // C1: If iOS dropped/coalesced an Ended event and reused fingerId on Began,
                        // release any stale owner of fid before assigning to the newly hit control.
                        if (JoyFingerId == fid)
                        {
                            JoyFingerId = -1;
                            MoveAxis = TouchVec2.Zero;
                            JoyKnobOffset = TouchVec2.Zero;
                        }
                        if (LookFingerId == fid)
                        {
                            LookFingerId = -1;
                        }
                        for (int b = 0; b < buttons.Count; b++)
                        {
                            if (buttons[b].FingerId == fid)
                                buttons[b].FingerId = -1;
                        }

                        TouchButtonState hit = null;
                        if (hitTestButton != null)
                        {
                            // Top utility buttons checked first
                            var bMenu = GetButton("MENU");
                            var bItems = GetButton("ITEMS");
                            if (bMenu != null && hitTestButton(bMenu.Spec.Id, t.Position))
                            {
                                hit = bMenu;
                            }
                            else if (bItems != null && hitTestButton(bItems.Spec.Id, t.Position))
                            {
                                hit = bItems;
                            }
                            else if (combatActive)
                            {
                                for (int b = 0; b < buttons.Count; b++)
                                {
                                    var cand = buttons[b];
                                    if (cand.Spec.IsTopUtility) continue;
                                    if (hitTestButton(cand.Spec.Id, t.Position))
                                    {
                                        hit = cand;
                                        break;
                                    }
                                }
                            }
                        }

                        if (hit != null)
                        {
                            hit.RegisterBegan(fid, unscaledTime, MinTapHold);
                            if (hit.Spec.ActionId == ACT_SPRINT)
                            {
                                OnManualSprintTap(unscaledTime, isCurrentlySprinting);
                            }
                            else if (string.Equals(hit.Spec.Id, "ITEMS", StringComparison.Ordinal))
                            {
                                TabToggled = !TabToggled;
                                TabDownFrame = frameCount;
                            }
                            else if (hit.Spec.IsTopUtility)
                            {
                                onUtilityTapped?.Invoke(hit.Spec.Id);
                            }
                            continue;
                        }

                        if (!combatActive) continue;

                        bool inDefaultJoyZone = t.Position.x < screenWidth * 0.42f && t.Position.y < screenHeight * 0.72f;
                        bool inCustomJoyHit = hitTestJoystick != null && hitTestJoystick(t.Position);
                        if (JoyFingerId == -1 && (inDefaultJoyZone || inCustomJoyHit))
                        {
                            JoyFingerId = fid;
                            JoyOriginScreen = t.Position;
                            JoyKnobOffset = TouchVec2.Zero;
                            MoveAxis = TouchVec2.Zero;
                            onJoystickBegan?.Invoke(t.Position);
                            continue;
                        }

                        if (LookFingerId == -1 && t.Position.x >= screenWidth * 0.35f)
                        {
                            LookFingerId = fid;
                        }
                    }
                    else if (t.Phase == TouchPhaseKind.Moved || t.Phase == TouchPhaseKind.Stationary)
                    {
                        if (combatActive && fid == JoyFingerId)
                        {
                            TouchVec2 delta = t.Position - JoyOriginScreen;
                            TouchVec2 deltaUi = delta / safeScale;
                            TouchVec2 clamped = TouchVec2.ClampMagnitude(deltaUi, JoyRadius);
                            JoyKnobOffset = clamped;
                            TouchVec2 norm = clamped / JoyRadius;
                            MoveAxis = norm.SqrLength > 0.012f ? norm : TouchVec2.Zero;
                        }
                        else if (combatActive && fid == LookFingerId)
                        {
                            if (t.Phase == TouchPhaseKind.Moved && t.DeltaPosition.SqrLength < 250f * 250f)
                                rawLookPx += t.DeltaPosition;
                        }
                        else if (combatActive)
                        {
                            for (int b = 0; b < buttons.Count; b++)
                            {
                                var btn = buttons[b];
                                if (btn.FingerId == fid && btn.Spec.AllowAimDrag && t.Phase == TouchPhaseKind.Moved)
                                {
                                    if (t.DeltaPosition.SqrLength < 250f * 250f)
                                        rawLookPx += t.DeltaPosition;
                                    break;
                                }
                            }
                        }
                    }
                    else if (t.Phase == TouchPhaseKind.Ended || t.Phase == TouchPhaseKind.Canceled)
                    {
                        if (fid == JoyFingerId)
                        {
                            JoyFingerId = -1;
                            MoveAxis = TouchVec2.Zero;
                            JoyKnobOffset = TouchVec2.Zero;
                        }
                        if (fid == LookFingerId)
                        {
                            LookFingerId = -1;
                        }
                        for (int b = 0; b < buttons.Count; b++)
                        {
                            if (buttons[b].FingerId == fid)
                                buttons[b].FingerId = -1;
                        }
                    }
                }
            }

            if (combatActive && rawLookPx.SqrLength > 0f && screenHeight > 0)
            {
                float k = LookScale / screenHeight;
                LookDeltaAxis = new TouchVec2(rawLookPx.x * k, rawLookPx.y * k);
            }
        }

        public void OnManualSprintTap(float unscaledTime, bool isCurrentlySprinting)
        {
            SprintPulsePending = true;
            NextAutoSprintRetryTime = unscaledTime + AutoSprintRetryCooldown;
            if (JoyFingerId != -1 && MoveAxis.Length > AutoSprintThreshold && isCurrentlySprinting)
            {
                ManualSprintSuppressed = true;
            }
            else if (!isCurrentlySprinting)
            {
                ManualSprintSuppressed = false;
            }
        }

        public void UpdateAutoSprint(float unscaledTime, bool isCurrentlySprinting, bool canSprintInMoveDirection)
        {
            IsCurrentlySprinting = isCurrentlySprinting;
            if (!IsCombatActive || JoyFingerId == -1 || MoveAxis.Length <= AutoSprintThreshold)
            {
                ManualSprintSuppressed = false;
                return;
            }

            if (!isCurrentlySprinting &&
                canSprintInMoveDirection &&
                !ManualSprintSuppressed &&
                unscaledTime >= NextAutoSprintRetryTime)
            {
                SprintPulsePending = true;
                NextAutoSprintRetryTime = unscaledTime + AutoSprintRetryCooldown;
            }
        }

        public float OnGetAxis(int playerId, int actionId)
        {
            if (playerId != ActivePlayerId || !IsCombatActive) return float.NaN;
            switch (actionId)
            {
                case ACT_MOVE_X: return JoyFingerId != -1 ? MoveAxis.x : float.NaN;
                case ACT_MOVE_Y: return JoyFingerId != -1 ? MoveAxis.y : float.NaN;
                case ACT_AIM_MOUSE_X: return LookDeltaAxis.x;
                case ACT_AIM_MOUSE_Y: return LookDeltaAxis.y;
                default: return float.NaN;
            }
        }

        public bool OnGetButton(int playerId, int actionId, bool inFixedTimeStep, double fixedStepTime)
        {
            if (playerId != ActivePlayerId || !IsCombatActive) return false;
            for (int i = 0; i < buttons.Count; i++)
            {
                var b = buttons[i];
                if (b.Spec.ActionId == actionId && !b.Spec.IsPulse)
                {
                    if (b.StepFixedButton(inFixedTimeStep, fixedStepTime))
                        return true;
                }
            }
            return false;
        }

        public bool OnGetButtonDown(int playerId, int actionId)
        {
            if (playerId != ActivePlayerId || !IsCombatActive) return false;
            if (actionId == ACT_SPRINT && SprintPulsePending)
            {
                SprintPulsePending = false;
                return true;
            }
            return false;
        }

        public bool OnGetButtonStr(int playerId, string actionName, int frameCount)
        {
            if (playerId != ActivePlayerId) return false;
            if ((TabToggled || frameCount == TabDownFrame) &&
                string.Equals(actionName, "info", StringComparison.OrdinalIgnoreCase))
                return true;
            return false;
        }

        public bool OnGetButtonDownStr(int playerId, string actionName, int frameCount)
        {
            if (playerId != ActivePlayerId) return false;
            if (frameCount == TabDownFrame &&
                string.Equals(actionName, "info", StringComparison.OrdinalIgnoreCase))
                return true;
            return false;
        }
    }

    public enum TouchOverlayMode
    {
        HiddenOutOfRun = 0,
        PauseMenu = 1,
        LayoutEditor = 2,
        InRunCombatOrModal = 3
    }

    public struct TouchOverlayState
    {
        public TouchOverlayMode Mode;
        public bool CanvasActive;
        public bool RaycasterEnabled;
        public bool CombatGroupActive;
        public bool TopMenuGroupActive;
        public bool TopItemsGroupActive;
        public bool PauseEditGroupActive;
        public bool EditorOverlayGroupActive;
        public bool CombatActive;
        public bool SimulateMouseWithTouches;
        public bool CancelUncommittedLayoutEdits;

        public static TouchOverlayState Evaluate(
            bool inRun,
            bool paused,
            bool isEditingLayout,
            bool uiBlocking,
            bool tabToggled)
        {
            if (!inRun)
            {
                return new TouchOverlayState
                {
                    Mode = TouchOverlayMode.HiddenOutOfRun,
                    CanvasActive = false,
                    RaycasterEnabled = false,
                    CombatGroupActive = false,
                    TopMenuGroupActive = false,
                    TopItemsGroupActive = false,
                    PauseEditGroupActive = false,
                    EditorOverlayGroupActive = false,
                    CombatActive = false,
                    SimulateMouseWithTouches = true,
                    CancelUncommittedLayoutEdits = isEditingLayout
                };
            }

            if (paused)
            {
                if (isEditingLayout)
                {
                    return new TouchOverlayState
                    {
                        Mode = TouchOverlayMode.LayoutEditor,
                        CanvasActive = true,
                        RaycasterEnabled = true,
                        CombatGroupActive = true,
                        TopMenuGroupActive = true,
                        TopItemsGroupActive = true,
                        PauseEditGroupActive = false,
                        EditorOverlayGroupActive = true,
                        CombatActive = false,
                        SimulateMouseWithTouches = false,
                        CancelUncommittedLayoutEdits = false
                    };
                }

                return new TouchOverlayState
                {
                    Mode = TouchOverlayMode.PauseMenu,
                    CanvasActive = true,
                    RaycasterEnabled = true,
                    CombatGroupActive = false,
                    TopMenuGroupActive = false,
                    TopItemsGroupActive = false,
                    PauseEditGroupActive = true,
                    EditorOverlayGroupActive = false,
                    CombatActive = false,
                    SimulateMouseWithTouches = true,
                    CancelUncommittedLayoutEdits = false
                };
            }

            bool combatActive = !uiBlocking && !tabToggled;
            return new TouchOverlayState
            {
                Mode = TouchOverlayMode.InRunCombatOrModal,
                CanvasActive = true,
                RaycasterEnabled = false,
                CombatGroupActive = combatActive,
                TopMenuGroupActive = true,
                TopItemsGroupActive = combatActive || tabToggled,
                PauseEditGroupActive = false,
                EditorOverlayGroupActive = false,
                CombatActive = combatActive,
                SimulateMouseWithTouches = !combatActive,
                CancelUncommittedLayoutEdits = isEditingLayout
            };
        }
    }
}
