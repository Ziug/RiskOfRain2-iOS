// Offline single-player NetworkManagerSystem implementation for iOS (no Steamworks / no EOS).
using System;
using System.Collections.Generic;
using RoR2;
using RoR2.Networking;
using PlatformID = RoR2.PlatformID;
using UnityEngine;
using UnityEngine.Networking;

namespace RoR2iOS
{
    public class NetworkManagerSystemIOS : NetworkManagerSystem
    {
        protected override void Start()
        {
            foreach (var ch in channels)
                connectionConfig.AddChannel(ch);
            connectionConfig.PacketSize = 1200;
            StartCoroutine(FireOnStartGlobalEvent());
        }

        protected override void Update()
        {
            UpdateTime(ref _unpredictedServerFrameTime, ref _unpredictedServerFrameTimeSmoothed, ref unpredictedServerFrameTimeVelocity, Time.deltaTime);
            EnsureDesiredHost();
            UpdateServer();
            UpdateClient();
        }

        protected override void EnsureDesiredHost()
        {
            if (serverShuttingDown || clientIsConnecting || (NetworkServer.active && isLoadingScene) || (!NetworkClient.active && isLoadingScene) || !SystemInitializerAttribute.hasExecuted)
                return;

            bool signedIn = LocalUserManager.isAnyUserSignedIn;
            if (desiredHost.isRemote && !signedIn)
                return;

            if (isNetworkActive && !actedUponDesiredHost && !desiredHost.DescribesCurrentHost())
            {
                Disconnect();
                return;
            }

            if (actedUponDesiredHost)
                return;

            if (desiredHost.hostType == HostDescription.HostType.Self)
            {
                if (NetworkServer.active) return;
                actedUponDesiredHost = true;
                maxConnections = desiredHost.hostingParameters.maxPlayers;
                NetworkServer.dontListen = true;
                if (!signedIn)
                    StartServer(connectionConfig, 4);
                else
                    StartHost(connectionConfig, 4);
            }
            else if (desiredHost.hostType == HostDescription.HostType.IPv4)
            {
                actedUponDesiredHost = true;
                singleton.networkAddress = desiredHost.addressPortPair.address;
                singleton.networkPort = desiredHost.addressPortPair.port;
                singleton.StartClient();
            }
        }

        public override void ForceCloseAllConnections() { }
        public override void CreateLocalLobby() { }
        public override void InitPlatformServer() { }

        public override NetworkConnection GetClient(PlatformID clientId)
        {
            if (!NetworkServer.active || NetworkServer.connections.Count == 0)
                return null;
            return NetworkServer.connections[0];
        }

        public override void OnServerConnect(NetworkConnection conn)
        {
            base.OnServerConnect(conn);
            if (NetworkUser.readOnlyInstancesList.Count >= maxConnections)
            {
                ServerKickClient(conn, new SimpleLocalizedKickReason("KICK_REASON_SERVERFULL", Array.Empty<string>()));
                return;
            }
            FireServerConnectGlobalEvent(conn);
        }

        public override void OnServerDisconnect(NetworkConnection conn)
        {
            FireServerDisconnectGlobalEvent(conn);
            if (conn.clientOwnedObjects != null)
            {
                foreach (var objId in new HashSet<NetworkInstanceId>(conn.clientOwnedObjects))
                {
                    var obj = NetworkServer.FindLocalObject(objId);
                    if (obj != null && obj.GetComponent<CharacterMaster>())
                    {
                        var ni = obj.GetComponent<NetworkIdentity>();
                        if (ni && ni.clientAuthorityOwner == conn)
                            ni.RemoveClientAuthority(conn);
                    }
                }
            }
            var pcs = conn.playerControllers;
            for (int i = 0; i < pcs.Count; i++)
            {
                var nu = pcs[i].gameObject.GetComponent<NetworkUser>();
                if (nu) Chat.SendPlayerDisconnectedMessage(nu);
            }
            base.OnServerDisconnect(conn);
        }

        public override void OnStopServer()
        {
            FireStopServerGlobalEvent();
            for (int i = 0; i < NetworkServer.connections.Count; i++)
            {
                var c = NetworkServer.connections[i];
                if (c != null) OnServerDisconnect(c);
            }
            if (serverNetworkSessionInstance)
                Destroy(serverNetworkSessionInstance);
            serverNetworkSessionInstance = null;
        }

        public override void ServerHandleClientDisconnect(NetworkConnection conn)
        {
            OnServerDisconnect(conn);
            conn.InvokeHandlerNoData(33);
            conn.Disconnect();
            conn.Dispose();
        }

        public override void ServerBanClient(NetworkConnection conn) { }
        protected override void KickClient(NetworkConnection conn, BaseKickReason reason) { }

        protected override NetworkUserId AddPlayerIdFromPlatform(NetworkConnection conn, AddPlayerMessage message, byte playerControllerId)
        {
            var id = NetworkUserId.FromIp(conn.address, playerControllerId);
            var auth = ServerAuthManager.FindAuthData(conn);
            var pid = auth != null ? auth.platformId : PlatformID.nil;
            if (pid != PlatformID.nil)
                id = NetworkUserId.FromId(pid.ID, playerControllerId);
            return id;
        }

        protected override AddPlayerMessage CreateClientAddPlayerMessage()
        {
            return new AddPlayerMessage
            {
                id = new PlatformID(1ul),
                steamAuthTicketData = Array.Empty<byte>()
            };
        }

        protected override void PlatformAuth(ref ClientAuthData data, NetworkConnection conn)
        {
            data.platformId = new PlatformID(1ul);
            data.authTicket = Array.Empty<byte>();
            data.entitlements = PlatformSystems.entitlementsSystem != null
                ? PlatformSystems.entitlementsSystem.BuildEntitlements()
                : Array.Empty<string>();
        }

        protected override void UpdateCheckInactiveConnections() { }
        protected override void UpdateServer() { }
        protected override void StartClient(PlatformID serverID) { }

        public override bool IsConnectedToServer(PlatformID serverID)
        {
            return client != null && client.connection != null && client.connection.isConnected && client.connection.address == "localServer";
        }

        protected override void PlatformClientSetPlayers(ConCommandArgs args)
        {
            if (client != null && client.connection != null)
                ClientSetPlayers(client.connection);
        }

        protected override void PlatformDisconnect(ConCommandArgs args)
        {
            singleton.desiredHost = HostDescription.none;
        }

        protected override void PlatformConnect(ConCommandArgs args)
        {
            var pair = args.GetArgAddressPortPair(0);
            if (!singleton) return;
            EnsureNetworkManagerNotBusy();
            singleton.desiredHost = new HostDescription(pair);
        }

        protected override void PlatformConnectP2P(ConCommandArgs args) { }

        protected override void PlatformHost(ConCommandArgs args)
        {
            if (!singleton || NetworkServer.active) return;
            int maxPlayers = SvMaxPlayersConVar.instance.intValue;
            singleton.desiredHost = new HostDescription(new HostDescription.HostingParameters
            {
                listen = false,
                maxPlayers = maxPlayers
            });
        }

        protected override void PlatformGetP2PSessionState(ConCommandArgs args) { }
        protected override void PlatformKick(ConCommandArgs args) { }
        protected override void PlatformBan(ConCommandArgs args) { }
    }
}
