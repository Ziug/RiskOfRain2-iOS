// Offline DLC entitlement resolver for iOS: unlocks DLC1 (Survivors of the Void) and DLC2 (Seekers of the Storm)
// when their converted Addressables bundles from the user's PC installation are present on device.
using System;
using System.Collections.Generic;
using System.IO;
using Path = System.IO.Path;
using RoR2;
using RoR2.ContentManagement;
using RoR2.EntitlementManagement;
using RoR2.Networking;
using UnityEngine;

namespace RoR2iOS
{
    public sealed class DlcEntitlementsIOS : IUserEntitementsResolverNetworkAndLocal
    {
        public const uint Dlc1SteamAppId = 1607890u;
        public const uint Dlc2SteamAppId = 2306620u;

        public const string Dlc1EntitlementName = "entitlementDLC1";
        public const string Dlc2EntitlementName = "entitlementDLC2";

        public const string Dlc1NameToken = "DLC1_NAME";
        public const string Dlc2NameToken = "DLC2_NAME";

        public const string Dlc1SentinelBundle = "ror2-dlc1-common_static_assets_all.bundle";
        public const string Dlc2SentinelBundle = "ror2-dlc2-common_static_assets_all.bundle";

        public static DlcEntitlementsIOS Instance { get; private set; }

        public bool HasDlc1 { get; }
        public bool HasDlc2 { get; }

        public event Action OnPlatformShopClosed;

        public DlcEntitlementsIOS(bool hasDlc1, bool hasDlc2)
        {
            HasDlc1 = hasDlc1;
            HasDlc2 = hasDlc2;
            Instance = this;
        }

        public static DlcEntitlementsIOS CreateFromBundleDirs(string appBundleDir, string docsBundleDir)
        {
            bool hasDlc1 = HasBundleInDirs(Dlc1SentinelBundle, "ror2-dlc1-*.bundle", appBundleDir, docsBundleDir);
            bool hasDlc2 = HasBundleInDirs(Dlc2SentinelBundle, "ror2-dlc2-*.bundle", appBundleDir, docsBundleDir);
            var instance = new DlcEntitlementsIOS(hasDlc1, hasDlc2);
            Debug.Log($"[R2] DLC entitlements: DLC1={hasDlc1} (Survivors of the Void), DLC2={hasDlc2} (Seekers of the Storm)");
            return instance;
        }

        static bool HasBundleInDirs(string sentinelFile, string pattern, string dirA, string dirB)
        {
            return HasBundleInDir(sentinelFile, pattern, dirA) || HasBundleInDir(sentinelFile, pattern, dirB);
        }

        static bool HasBundleInDir(string sentinelFile, string pattern, string dir)
        {
            if (string.IsNullOrEmpty(dir) || !Directory.Exists(dir)) return false;
            if (File.Exists(Path.Combine(dir, sentinelFile))) return true;
            try
            {
                return Directory.GetFiles(dir, pattern).Length > 0;
            }
            catch
            {
                return false;
            }
        }

        public void RegisterWithEntitlementManager()
        {
            try
            {
                EntitlementManager.collectLocalUserEntitlementResolvers += AddLocalResolver;
                EntitlementManager.collectNetworkUserEntitlementResolvers += AddNetworkResolver;
            }
            catch (InvalidOperationException e)
            {
                Debug.LogWarning("[R2] EntitlementManager already locked before RegisterWithEntitlementManager: " + e.Message);
            }
        }

        void AddLocalResolver(Action<IUserEntitlementResolver<LocalUser>> add) => add(this);
        void AddNetworkResolver(Action<IUserEntitlementResolver<NetworkUser>> add) => add(this);

        public bool IsContentPackEnabled(string packIdentifier)
        {
            if (string.IsNullOrEmpty(packIdentifier)) return true;
            if (string.Equals(packIdentifier, "RoR2.DLC1", StringComparison.Ordinal)) return HasDlc1;
            if (string.Equals(packIdentifier, "RoR2.DLC2", StringComparison.Ordinal)) return HasDlc2;
            if (packIdentifier.StartsWith("RoR2.DLC", StringComparison.Ordinal)) return false;
            return true;
        }

        public bool IsEntitlementOwned(EntitlementDef entitlementDef)
        {
            if (ReferenceEquals(entitlementDef, null)) return false;

            if (entitlementDef.steamAppId == Dlc1SteamAppId) return HasDlc1;
            if (entitlementDef.steamAppId == Dlc2SteamAppId) return HasDlc2;

            if (string.Equals(entitlementDef.nameToken, Dlc1NameToken, StringComparison.Ordinal)) return HasDlc1;
            if (string.Equals(entitlementDef.nameToken, Dlc2NameToken, StringComparison.Ordinal)) return HasDlc2;

            string objName = TryGetUnityObjectName(entitlementDef);
            if (!string.IsNullOrEmpty(objName))
            {
                if (string.Equals(objName, Dlc1EntitlementName, StringComparison.OrdinalIgnoreCase)) return HasDlc1;
                if (string.Equals(objName, Dlc2EntitlementName, StringComparison.OrdinalIgnoreCase)) return HasDlc2;
            }

            return false;
        }

        static string TryGetUnityObjectName(UnityEngine.Object obj)
        {
            try
            {
                return obj != null ? obj.name : null;
            }
            catch
            {
                return null;
            }
        }

        bool IUserEntitlementResolver<LocalUser>.CheckUserHasEntitlement(LocalUser localUser, EntitlementDef entitlementDef)
        {
            return IsEntitlementOwned(entitlementDef);
        }

        event Action IUserEntitlementResolver<LocalUser>.onEntitlementsChanged
        {
            add { }
            remove { }
        }

        bool IUserEntitlementResolver<NetworkUser>.CheckUserHasEntitlement(NetworkUser networkUser, EntitlementDef entitlementDef)
        {
            if (!networkUser) return false;
            if (networkUser.isLocalPlayer) return IsEntitlementOwned(entitlementDef);

            var conn = networkUser.connectionToClient;
            if (conn != null)
            {
                var auth = ServerAuthManager.FindAuthData(conn);
                if (auth != null && auth.platformId.isValid)
                    return EntitlementAbstractions.VerifyRemoteUser(auth, entitlementDef);
                if (conn.address == "localServer")
                    return IsEntitlementOwned(entitlementDef);
            }
            return false;
        }

        event Action IUserEntitlementResolver<NetworkUser>.onEntitlementsChanged
        {
            add { }
            remove { }
        }

        public string[] BuildEntitlements()
        {
            var list = new List<string>(2);
            var defs = ContentManager.entitlementDefs;
            if (defs != null && defs.Length > 0)
            {
                for (int i = 0; i < defs.Length; i++)
                {
                    var def = defs[i];
                    if (!IsEntitlementOwned(def)) continue;
                    var n = TryGetUnityObjectName(def);
                    if (string.IsNullOrEmpty(n))
                    {
                        if (def.steamAppId == Dlc1SteamAppId || string.Equals(def.nameToken, Dlc1NameToken, StringComparison.Ordinal))
                            n = Dlc1EntitlementName;
                        else if (def.steamAppId == Dlc2SteamAppId || string.Equals(def.nameToken, Dlc2NameToken, StringComparison.Ordinal))
                            n = Dlc2EntitlementName;
                    }
                    if (!string.IsNullOrEmpty(n) && !list.Contains(n))
                        list.Add(n);
                }
                return list.ToArray();
            }

            if (HasDlc1) list.Add(Dlc1EntitlementName);
            if (HasDlc2) list.Add(Dlc2EntitlementName);
            return list.ToArray();
        }

        public void LaunchPlatformShop(EntitlementDef entitlementDef)
        {
            OnPlatformShopClosed?.Invoke();
        }

        public void LaunchPlatformShopAllProducts()
        {
            OnPlatformShopClosed?.Invoke();
        }
    }
}
