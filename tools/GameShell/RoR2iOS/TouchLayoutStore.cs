using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace RoR2iOS
{
    public interface ITouchLayoutStorage
    {
        string Load();
        void Save(string data);
        void Delete();
    }

    public sealed class MemoryTouchLayoutStorage : ITouchLayoutStorage
    {
        string stored;

        public MemoryTouchLayoutStorage(string initialData = null)
        {
            stored = initialData;
        }

        public string Load() => stored;

        public void Save(string data) => stored = data;

        public void Delete() => stored = null;
    }

    public struct TouchLayoutRect
    {
        public float MinX;
        public float MinY;
        public float MaxX;
        public float MaxY;

        public TouchLayoutRect(float minX, float minY, float maxX, float maxY)
        {
            MinX = minX;
            MinY = minY;
            MaxX = maxX;
            MaxY = maxY;
        }
    }

    public sealed class ControlLayoutSpec
    {
        public string Id { get; }
        public float AnchorX { get; }
        public float AnchorY { get; }
        public float PosX { get; set; }
        public float PosY { get; set; }
        public float Width { get; }
        public float Height { get; }
        public bool IsCircle { get; }

        public ControlLayoutSpec(
            string id,
            float anchorX,
            float anchorY,
            float posX,
            float posY,
            float width,
            float height,
            bool isCircle)
        {
            Id = id;
            AnchorX = anchorX;
            AnchorY = anchorY;
            PosX = posX;
            PosY = posY;
            Width = width;
            Height = height;
            IsCircle = isCircle;
        }

        public ControlLayoutSpec Clone()
        {
            return new ControlLayoutSpec(Id, AnchorX, AnchorY, PosX, PosY, Width, Height, IsCircle);
        }
    }

    public sealed class TouchLayoutStore
    {
        public const int FormatVersion = 1;
        public const float DefaultMargin = 8f;

        readonly ITouchLayoutStorage storage;
        readonly List<ControlLayoutSpec> committed = new List<ControlLayoutSpec>();
        readonly List<ControlLayoutSpec> draft = new List<ControlLayoutSpec>();
        readonly Dictionary<string, ControlLayoutSpec> committedById = new Dictionary<string, ControlLayoutSpec>(StringComparer.Ordinal);
        readonly Dictionary<string, ControlLayoutSpec> draftById = new Dictionary<string, ControlLayoutSpec>(StringComparer.Ordinal);

        public bool IsEditing { get; private set; }

        public TouchLayoutStore(ITouchLayoutStorage storage)
        {
            this.storage = storage ?? new MemoryTouchLayoutStorage();
            ResetListToDefaults(committed, committedById);
            CopySpecs(committed, draft, draftById);
            LoadFromStorage();
        }

        public static List<ControlLayoutSpec> DefaultLayouts()
        {
            return new List<ControlLayoutSpec>
            {
                new ControlLayoutSpec("JOYSTICK", 0f, 0f, 195f, 195f, 260f, 260f, true),
                new ControlLayoutSpec("MENU",     0f, 1f,  82f, -44f, 126f,  54f, false),
                new ControlLayoutSpec("ITEMS",    0f, 1f, 228f, -44f, 126f,  54f, false),
                // Relocated RUN / SPRINT button on right side above JUMP (-84, 330)
                new ControlLayoutSpec("RUN",      1f, 0f, -84f, 470f, 104f, 104f, true),
                new ControlLayoutSpec("SHOOT",    1f, 0f,-215f, 175f, 168f, 168f, true),
                new ControlLayoutSpec("JUMP",     1f, 0f, -84f, 330f, 120f, 120f, true),
                new ControlLayoutSpec("ULT",      1f, 0f,-225f, 375f, 116f, 116f, true),
                new ControlLayoutSpec("M2",       1f, 0f,-370f, 305f, 118f, 118f, true),
                new ControlLayoutSpec("SHIFT",    1f, 0f,-400f, 150f, 118f, 118f, true),
                new ControlLayoutSpec("EQ",       1f, 0f,-365f, 445f, 104f, 104f, true),
                new ControlLayoutSpec("USE",      1f, 0f,-545f, 150f, 116f, 116f, true),
            };
        }

        public IReadOnlyList<ControlLayoutSpec> GetActiveSpecs()
        {
            return IsEditing ? draft : committed;
        }

        public ControlLayoutSpec GetSpec(string id)
        {
            if (string.IsNullOrEmpty(id)) return null;
            var map = IsEditing ? draftById : committedById;
            return map.TryGetValue(id, out var spec) ? spec : null;
        }

        public ControlLayoutSpec GetCommittedSpec(string id)
        {
            if (string.IsNullOrEmpty(id)) return null;
            return committedById.TryGetValue(id, out var spec) ? spec : null;
        }

        public void LoadFromStorage()
        {
            ResetListToDefaults(committed, committedById);
            string raw = null;
            try
            {
                raw = storage.Load();
            }
            catch
            {
                raw = null;
            }

            if (!string.IsNullOrEmpty(raw))
            {
                ApplySerializedOverrides(raw, committedById);
            }

            if (!IsEditing)
            {
                CopySpecs(committed, draft, draftById);
            }
        }

        public void BeginEdit()
        {
            CopySpecs(committed, draft, draftById);
            IsEditing = true;
        }

        public bool SetDraftPosition(string id, float posX, float posY)
        {
            if (!IsEditing || string.IsNullOrEmpty(id)) return false;
            if (!draftById.TryGetValue(id, out var spec)) return false;
            if (float.IsNaN(posX) || float.IsInfinity(posX) || float.IsNaN(posY) || float.IsInfinity(posY))
                return false;

            spec.PosX = posX;
            spec.PosY = posY;
            return true;
        }

        public bool SetClampedDraftPosition(
            string id,
            float posX,
            float posY,
            float safeWidth,
            float safeHeight,
            float margin = DefaultMargin)
        {
            if (!IsEditing || string.IsNullOrEmpty(id)) return false;
            if (!draftById.TryGetValue(id, out var spec)) return false;
            if (float.IsNaN(posX) || float.IsInfinity(posX) || float.IsNaN(posY) || float.IsInfinity(posY))
                return false;

            ClampAnchorPosition(spec, posX, posY, safeWidth, safeHeight, margin, out var clampedX, out var clampedY);
            spec.PosX = clampedX;
            spec.PosY = clampedY;
            return true;
        }

        public void ClampAllCommittedToBounds(float safeWidth, float safeHeight, float margin = DefaultMargin)
        {
            if (safeWidth <= 1f || safeHeight <= 1f) return;
            for (int i = 0; i < committed.Count; i++)
            {
                var spec = committed[i];
                ClampAnchorPosition(spec, spec.PosX, spec.PosY, safeWidth, safeHeight, margin, out var cx, out var cy);
                spec.PosX = cx;
                spec.PosY = cy;
            }
            if (!IsEditing)
                CopySpecs(committed, draft, draftById);
        }

        public void SaveEdit()
        {
            if (IsEditing)
            {
                CopySpecs(draft, committed, committedById);
                IsEditing = false;
            }

            string json = Serialize(committed);
            storage.Save(json);
        }

        public void CancelEdit()
        {
            CopySpecs(committed, draft, draftById);
            IsEditing = false;
        }

        public void ResetToDefaults()
        {
            ResetListToDefaults(committed, committedById);
            CopySpecs(committed, draft, draftById);
            storage.Delete();
        }

        public static void ClampAnchorPosition(
            ControlLayoutSpec spec,
            float posX,
            float posY,
            float safeWidth,
            float safeHeight,
            float margin,
            out float clampedPosX,
            out float clampedPosY)
        {
            if (safeWidth <= 1f || safeHeight <= 1f)
            {
                clampedPosX = posX;
                clampedPosY = posY;
                return;
            }

            float halfW = spec.Width * 0.5f;
            float halfH = spec.Height * 0.5f;
            float minCenterX = halfW + margin;
            float maxCenterX = safeWidth - halfW - margin;
            float minCenterY = halfH + margin;
            float maxCenterY = safeHeight - halfH - margin;

            float centerX = spec.AnchorX * safeWidth + posX;
            float centerY = spec.AnchorY * safeHeight + posY;

            centerX = minCenterX > maxCenterX
                ? safeWidth * 0.5f
                : Clamp(centerX, minCenterX, maxCenterX);
            centerY = minCenterY > maxCenterY
                ? safeHeight * 0.5f
                : Clamp(centerY, minCenterY, maxCenterY);

            clampedPosX = centerX - spec.AnchorX * safeWidth;
            clampedPosY = centerY - spec.AnchorY * safeHeight;
        }

        public static void ComputeCenterInSafeRoot(
            ControlLayoutSpec spec,
            float safeWidth,
            float safeHeight,
            out float centerX,
            out float centerY)
        {
            centerX = spec.AnchorX * safeWidth + spec.PosX;
            centerY = spec.AnchorY * safeHeight + spec.PosY;
        }

        public static TouchLayoutRect ComputeBoundsInSafeRoot(
            ControlLayoutSpec spec,
            float safeWidth,
            float safeHeight)
        {
            ComputeCenterInSafeRoot(spec, safeWidth, safeHeight, out var cx, out var cy);
            float hw = spec.Width * 0.5f;
            float hh = spec.Height * 0.5f;
            return new TouchLayoutRect(cx - hw, cy - hh, cx + hw, cy + hh);
        }

        public static bool HitTestOverlap(
            ControlLayoutSpec a,
            ControlLayoutSpec b,
            float safeWidth,
            float safeHeight)
        {
            if (a == null || b == null) return false;
            ComputeCenterInSafeRoot(a, safeWidth, safeHeight, out var ax, out var ay);
            ComputeCenterInSafeRoot(b, safeWidth, safeHeight, out var bx, out var by);

            if (a.IsCircle && b.IsCircle)
            {
                float radA = Math.Max(a.Width, a.Height) * 0.56f;
                float radB = Math.Max(b.Width, b.Height) * 0.56f;
                float dx = ax - bx;
                float dy = ay - by;
                float minD = radA + radB;
                return (dx * dx + dy * dy) <= (minD * minD);
            }

            float halfWA = a.IsCircle ? a.Width * 0.56f : a.Width * 0.5f + 8f;
            float halfHA = a.IsCircle ? a.Height * 0.56f : a.Height * 0.5f + 8f;
            float halfWB = b.IsCircle ? b.Width * 0.56f : b.Width * 0.5f + 8f;
            float halfHB = b.IsCircle ? b.Height * 0.56f : b.Height * 0.5f + 8f;

            return Math.Abs(ax - bx) <= (halfWA + halfWB) &&
                   Math.Abs(ay - by) <= (halfHA + halfHB);
        }

        public static string Serialize(IReadOnlyList<ControlLayoutSpec> specs)
        {
            var sb = new StringBuilder(512);
            sb.Append("{\"version\":").Append(FormatVersion).Append(",\"controls\":[");
            for (int i = 0; i < specs.Count; i++)
            {
                if (i > 0) sb.Append(',');
                var s = specs[i];
                sb.Append("{\"id\":\"");
                AppendEscaped(sb, s.Id);
                sb.Append("\",\"x\":").Append(s.PosX.ToString("R", CultureInfo.InvariantCulture));
                sb.Append(",\"y\":").Append(s.PosY.ToString("R", CultureInfo.InvariantCulture));
                sb.Append('}');
            }
            sb.Append("]}");
            return sb.ToString();
        }

        static void ApplySerializedOverrides(string json, Dictionary<string, ControlLayoutSpec> target)
        {
            int idx = 0;
            int n = json.Length;
            while (idx < n)
            {
                int objStart = json.IndexOf('{', idx);
                if (objStart < 0) break;

                // Look for an inner control object containing "id"
                int nextBrace = json.IndexOf('{', objStart + 1);
                int objEnd = json.IndexOf('}', objStart + 1);
                if (objEnd < 0) break;

                if (nextBrace >= 0 && nextBrace < objEnd)
                {
                    idx = nextBrace;
                    continue;
                }

                string slice = json.Substring(objStart + 1, objEnd - objStart - 1);
                if (TryExtractStringField(slice, "id", out var id) &&
                    TryExtractFloatField(slice, "x", out var px) &&
                    TryExtractFloatField(slice, "y", out var py) &&
                    target.TryGetValue(id, out var spec))
                {
                    spec.PosX = px;
                    spec.PosY = py;
                }

                idx = objEnd + 1;
            }
        }

        static bool TryExtractStringField(string objSlice, string fieldName, out string value)
        {
            value = null;
            string token = "\"" + fieldName + "\"";
            int keyIdx = objSlice.IndexOf(token, StringComparison.Ordinal);
            if (keyIdx < 0) return false;

            int colon = objSlice.IndexOf(':', keyIdx + token.Length);
            if (colon < 0) return false;

            int q1 = objSlice.IndexOf('"', colon + 1);
            if (q1 < 0) return false;

            int q2 = q1 + 1;
            while (q2 < objSlice.Length)
            {
                if (objSlice[q2] == '"' && objSlice[q2 - 1] != '\\')
                    break;
                q2++;
            }
            if (q2 >= objSlice.Length) return false;

            value = objSlice.Substring(q1 + 1, q2 - q1 - 1);
            return true;
        }

        static bool TryExtractFloatField(string objSlice, string fieldName, out float value)
        {
            value = 0f;
            string token = "\"" + fieldName + "\"";
            int keyIdx = objSlice.IndexOf(token, StringComparison.Ordinal);
            if (keyIdx < 0) return false;

            int colon = objSlice.IndexOf(':', keyIdx + token.Length);
            if (colon < 0) return false;

            int start = colon + 1;
            while (start < objSlice.Length && char.IsWhiteSpace(objSlice[start]))
                start++;

            int end = start;
            while (end < objSlice.Length && objSlice[end] != ',' && objSlice[end] != '}' && !char.IsWhiteSpace(objSlice[end]))
                end++;

            if (end <= start) return false;
            string num = objSlice.Substring(start, end - start);
            if (!float.TryParse(num, NumberStyles.Float, CultureInfo.InvariantCulture, out value))
                return false;

            return !float.IsNaN(value) && !float.IsInfinity(value);
        }

        static void AppendEscaped(StringBuilder sb, string text)
        {
            for (int i = 0; i < text.Length; i++)
            {
                char c = text[i];
                if (c == '"' || c == '\\') sb.Append('\\');
                sb.Append(c);
            }
        }

        static void ResetListToDefaults(List<ControlLayoutSpec> list, Dictionary<string, ControlLayoutSpec> map)
        {
            list.Clear();
            map.Clear();
            var defaults = DefaultLayouts();
            for (int i = 0; i < defaults.Count; i++)
            {
                var item = defaults[i];
                list.Add(item);
                map[item.Id] = item;
            }
        }

        static void CopySpecs(
            List<ControlLayoutSpec> src,
            List<ControlLayoutSpec> dst,
            Dictionary<string, ControlLayoutSpec> dstMap)
        {
            dst.Clear();
            dstMap.Clear();
            for (int i = 0; i < src.Count; i++)
            {
                var copy = src[i].Clone();
                dst.Add(copy);
                dstMap[copy.Id] = copy;
            }
        }

        static float Clamp(float v, float min, float max)
        {
            if (v < min) return min;
            if (v > max) return max;
            return v;
        }
    }
}
