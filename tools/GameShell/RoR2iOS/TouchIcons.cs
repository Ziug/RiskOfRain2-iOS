using UnityEngine;

namespace RoR2iOS
{
    /// <summary>
    /// Procedural anti-aliased SDF icon sprites for RoR2 iOS touch controls.
    /// Used directly for Jump / Interact / Menu and as immediate fallbacks for
    /// Sprint (upgraded to RoR2's built-in texSprintIcon) and Items (upgraded to
    /// RoR2's built-in texInventoryIconOutlined) once the HUD is active.
    /// </summary>
    internal static class TouchIcons
    {
        public static Sprite MakeWhiteSprite()
        {
            const int s = 4;
            var tex = new Texture2D(s, s, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            var px = new Color[s * s];
            for (int i = 0; i < px.Length; i++) px[i] = Color.white;
            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, s, s), new Vector2(0.5f, 0.5f));
        }

        public static Sprite MakeRoundedSquareFrameSprite(int size, float cornerRadius, float borderWidth)
        {
            var tex = new Texture2D(size, size, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            var px = new Color[size * size];
            float half = (size - 1) * 0.5f;
            float b = half - 1.5f;

            for (int y = 0; y < size; y++)
            {
                for (int x = 0; x < size; x++)
                {
                    float d = SdRoundedBox(x - half, y - half, b, b, cornerRadius);
                    if (d > 1f)
                    {
                        px[y * size + x] = Color.clear;
                    }
                    else
                    {
                        float aa = Mathf.Clamp01(0.5f - d);
                        float borderMix = Mathf.Clamp01((d + borderWidth) / 1.5f);
                        float a = Mathf.Lerp(0.72f, 0.96f, borderMix) * aa;
                        float rgb = Mathf.Lerp(0.84f, 1f, borderMix);
                        px[y * size + x] = new Color(rgb, rgb, rgb, a);
                    }
                }
            }
            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, size, size), new Vector2(0.5f, 0.5f));
        }

        /// <summary>
        /// Dynamic running-person silhouette (matching RoR2's Quick Ping / Sprint icon style).
        /// Rendered in white so Image.color tints it cleanly (e.g. green when sprinting).
        /// </summary>
        public static Sprite MakeRunSprite(int size = 128)
        {
            return BuildSdfSprite(size, (u, v) =>
            {
                // Normalized coords u, v in [-1, 1], +v is up
                float d = 1e6f;
                // Head
                d = Mathf.Min(d, SdCircle(u - 0.16f, v - 0.54f, 0.16f));
                // Torso (leaning forward right)
                d = Mathf.Min(d, SdSegment(u, v, -0.06f, 0.00f, 0.08f, 0.34f) - 0.095f);
                // Front arm (bent forward & up)
                d = Mathf.Min(d, SdSegment(u, v, 0.06f, 0.28f, 0.30f, 0.16f) - 0.072f);
                d = Mathf.Min(d, SdSegment(u, v, 0.30f, 0.16f, 0.48f, 0.30f) - 0.065f);
                // Back arm (bent back & down)
                d = Mathf.Min(d, SdSegment(u, v, 0.04f, 0.28f, -0.24f, 0.30f) - 0.072f);
                d = Mathf.Min(d, SdSegment(u, v, -0.24f, 0.30f, -0.40f, 0.14f) - 0.065f);
                // Front leg (knee forward, foot down-back)
                d = Mathf.Min(d, SdSegment(u, v, -0.04f, 0.00f, 0.24f, -0.14f) - 0.082f);
                d = Mathf.Min(d, SdSegment(u, v, 0.24f, -0.14f, 0.06f, -0.50f) - 0.072f);
                // Back leg (extended back-down)
                d = Mathf.Min(d, SdSegment(u, v, -0.06f, -0.02f, -0.32f, -0.28f) - 0.082f);
                d = Mathf.Min(d, SdSegment(u, v, -0.32f, -0.28f, -0.52f, -0.50f) - 0.070f);
                return d;
            });
        }

        /// <summary>
        /// Double upward chevron + subtle launch line (universally clear Jump glyph).
        /// </summary>
        public static Sprite MakeJumpSprite(int size = 128)
        {
            return BuildSdfSprite(size, (u, v) =>
            {
                float d = 1e6f;
                // Upper chevron
                d = Mathf.Min(d, SdSegment(u, v, -0.44f, 0.12f, 0.0f, 0.54f) - 0.085f);
                d = Mathf.Min(d, SdSegment(u, v, 0.44f, 0.12f, 0.0f, 0.54f) - 0.085f);
                // Lower chevron
                d = Mathf.Min(d, SdSegment(u, v, -0.44f, -0.28f, 0.0f, 0.14f) - 0.085f);
                d = Mathf.Min(d, SdSegment(u, v, 0.44f, -0.28f, 0.0f, 0.14f) - 0.085f);
                // Ground bar
                d = Mathf.Min(d, SdSegment(u, v, -0.34f, -0.56f, 0.34f, -0.56f) - 0.055f);
                return d;
            });
        }

        /// <summary>
        /// Hand with extended index finger touching a circle (tinted yellow on USE button).
        /// </summary>
        public static Sprite MakeInteractSprite(int size = 128)
        {
            return BuildSdfSprite(size, (u, v) =>
            {
                float d = 1e6f;

                // Target circle / ring being touched at the top by the index fingertip
                float ring = Mathf.Abs(SdCircle(u + 0.06f, v - 0.44f, 0.26f)) - 0.052f;
                // Keep a clean gap where the fingertip overlaps the lower arc of the ring
                d = Mathf.Min(d, ring);

                // Extended index finger reaching up to touch the center of the circle
                d = Mathf.Min(d, SdSegment(u, v, -0.06f, -0.10f, -0.06f, 0.40f) - 0.088f);

                // Three curled fingers to the right of the index finger
                d = Mathf.Min(d, SdSegment(u, v, 0.11f, -0.14f, 0.11f, 0.06f) - 0.082f);
                d = Mathf.Min(d, SdSegment(u, v, 0.26f, -0.18f, 0.26f, 0.00f) - 0.078f);
                d = Mathf.Min(d, SdSegment(u, v, 0.40f, -0.24f, 0.40f, -0.08f) - 0.072f);

                // Palm
                d = Mathf.Min(d, SdRoundedBox(u - 0.10f, v + 0.34f, 0.30f, 0.25f, 0.15f));

                // Thumb angled to the left
                d = Mathf.Min(d, SdSegment(u, v, -0.12f, -0.34f, -0.34f, -0.12f) - 0.082f);

                return d;
            });
        }

        /// <summary>
        /// 2x2 rounded-square item grid fallback for ITEMS (TAB).
        /// </summary>
        public static Sprite MakeItemsSprite(int size = 128)
        {
            return BuildSdfSprite(size, (u, v) =>
            {
                float au = Mathf.Abs(u);
                float av = Mathf.Abs(v);
                return SdRoundedBox(au - 0.28f, av - 0.28f, 0.19f, 0.19f, 0.06f);
            });
        }

        /// <summary>
        /// Three-bar hamburger menu icon for MENU (ESC).
        /// </summary>
        public static Sprite MakeMenuSprite(int size = 128)
        {
            return BuildSdfSprite(size, (u, v) =>
            {
                float d = 1e6f;
                d = Mathf.Min(d, SdSegment(u, v, -0.46f, 0.36f, 0.46f, 0.36f) - 0.085f);
                d = Mathf.Min(d, SdSegment(u, v, -0.46f, 0.00f, 0.46f, 0.00f) - 0.085f);
                d = Mathf.Min(d, SdSegment(u, v, -0.46f, -0.36f, 0.46f, -0.36f) - 0.085f);
                return d;
            });
        }

        delegate float SdfFunc(float u, float v);

        static Sprite BuildSdfSprite(int size, SdfFunc sdf)
        {
            var tex = new Texture2D(size, size, TextureFormat.RGBA32, false);
            tex.filterMode = FilterMode.Bilinear;
            tex.wrapMode = TextureWrapMode.Clamp;
            var px = new Color[size * size];
            float inv = 2f / (size - 1);
            float aaWidth = 2.4f / size;

            for (int y = 0; y < size; y++)
            {
                float v = y * inv - 1f;
                for (int x = 0; x < size; x++)
                {
                    float u = x * inv - 1f;
                    float d = sdf(u, v);
                    // Crisp dark outline + solid white fill for readability over any stage background
                    if (d <= 0f)
                    {
                        float alpha = Mathf.Clamp01(-d / aaWidth + 0.5f);
                        px[y * size + x] = new Color(1f, 1f, 1f, alpha);
                    }
                    else if (d < 0.075f)
                    {
                        float outerAlpha = Mathf.Clamp01((0.075f - d) / aaWidth);
                        px[y * size + x] = new Color(0f, 0f, 0f, 0.65f * outerAlpha);
                    }
                    else
                    {
                        px[y * size + x] = Color.clear;
                    }
                }
            }

            tex.SetPixels(px);
            tex.Apply();
            return Sprite.Create(tex, new Rect(0, 0, size, size), new Vector2(0.5f, 0.5f));
        }

        static float SdCircle(float x, float y, float r)
        {
            return Mathf.Sqrt(x * x + y * y) - r;
        }

        static float SdSegment(float px, float py, float ax, float ay, float bx, float by)
        {
            float pax = px - ax, pay = py - ay;
            float bax = bx - ax, bay = by - ay;
            float denom = bax * bax + bay * bay;
            float h = denom > 1e-6f ? Mathf.Clamp01((pax * bax + pay * bay) / denom) : 0f;
            float dx = pax - bax * h;
            float dy = pay - bay * h;
            return Mathf.Sqrt(dx * dx + dy * dy);
        }

        static float SdRoundedBox(float x, float y, float bx, float by, float r)
        {
            float qx = Mathf.Abs(x) - bx + r;
            float qy = Mathf.Abs(y) - by + r;
            float ox = Mathf.Max(qx, 0f);
            float oy = Mathf.Max(qy, 0f);
            return Mathf.Sqrt(ox * ox + oy * oy) + Mathf.Min(Mathf.Max(qx, qy), 0f) - r;
        }
    }
}
