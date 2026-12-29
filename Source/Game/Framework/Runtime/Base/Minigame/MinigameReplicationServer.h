/**
 * @file MinigameReplicationServer.h
 * @brief 서버가 들어간 하위 레벨 미니게임을 클라이언트에 알립니다 — 목록 복제와 준비 확인(`MinigameSubsystem` 가 쥐고 돌린다).
 * @details 하위 레벨은 프로세스마다 더한다(`SceneSubLevelSubsystem`). 서버만 더하면 서버에는 서 있는 바닥 · 벽이 클라이언트에는 없어, 그 자리를 걷는 예측이 어긋나고 늦은 참가자는 영영 보지 못한다.
 *          언리얼 서버가 스트리밍 레벨을 클라이언트에 알리고 보임을 되받는(`ClientUpdateLevelStreamingStatus` · `ServerUpdateLevelVisibility`) 자리다.
 *          - 목록. 서버는 들어간 하위 레벨 전부를 아래부터 순서대로 싣는다(몇 개뿐이라 바뀔 때마다 전부). 월드에 들어온 연결에는 비었어도 한 번 보낸다. 클라이언트는 받기 전에는 자기 월드가 다 섰는지 모른다.
 *          - 이름만 싣는다. 맵 경로는 선에 없다 — 받은 쪽이 자기 팩의 미니게임 정의를 이름으로 읽는다(서버가 임의의 파일을 열게 하지 못한다). 이름은 정해진 글자만 받는다.
 *          - 준비 확인. 모두가 맵 문서를 다 읽을 때까지 서버도 짓지 않고 기다렸다가 함께 짓는다(`SubLevelBuildStart::OnRelease`). 읽지 못한 연결 · 떠난 연결은 기다리지 않는다.
 *            답하지 않는 연결 하나가 서버를 붙잡지 못하게 기다림에는 한도가 있다(엔진 설정 `_minigame._subLevelReady`) — 늦은 클라이언트는 자기 준비가 끝나면 짓는다.
 *          - 씬이 바뀌면 월드 세대가 바뀌어 목록은 비고 다시 시작한다(`NetWorldMessageTable`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/World/Scene/SubLevelSnapshot.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetLiveItemList.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/NetProtocol.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;

    /** @brief 서버가 들어간 하위 레벨 하나이고, 그대로 목록 메시지의 항목입니다. */
    REFLECT()
    struct MinigameNetEntry
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = MinigameNetMessage::kMaxNameLength )
        string _name; ///< 미니게임 이름(하위 레벨 이름)
        PROPERTY()
        SubLevelPlacement _placement{}; ///< 절대 자리
        PROPERTY()
        uint32 _entryID{ 0 }; ///< 들어갈 때마다 새로 매긴다 — 같은 미니게임에 다시 들어간 것을 가른다
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bReleased{ SW_FALSE }; ///< 짓는다
    };

    /** @brief 서버가 들어간 하위 레벨 목록(전부) 본문입니다. */
    REFLECT()
    struct MinigameStateBody
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = MinigameNetMessage::kMaxEntry )
        vector<MinigameNetEntry> _listEntry{};
    };

    /** @brief 그 번호의 맵을 다 읽었는지의 답 본문입니다. */
    REFLECT()
    struct MinigameReadyBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _entryID{ 0 };
        PROPERTY()
        bool _bLoaded{ false }; ///< false 는 읽지 못했다
    };

    /** @brief 하위 레벨 미니게임 복제의 메시지 표입니다. */
    struct MinigameNetMessage
    {
        using Table = NetWorldMessageTable<NetMessageRange::kRuntime,
                                           NetMessageBodyDesc<struct MinigameNetStateMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MinigameStateBody>,
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct MinigameNetReadyMessage, 1, NetMessageDirection::ToServer, NetChannelType::ReliableOrdered, MinigameReadyBody>, NetRequestLimit::kCommand>>;

        static constexpr uint32 kMaxEntry      = 16; ///< 목록의 상한 — 쌓는 깊이 한도보다 넉넉하다
        static constexpr int32  kMaxNameLength = 64; ///< 미니게임 이름의 상한(바이트)

        /** @brief 미니게임 이름으로 받을 수 있는 글이면 true 입니다(`[a-z0-9_]`, 1 ~ `kMaxNameLength`) — 이름은 파일 경로가 된다. */
        [[nodiscard]] static SW_GAME_API bool isValidName( string_view name );
    };

    /**
     * @class MinigameReplicationServer
     * @brief 서버 쪽 — 하위 레벨 목록을 보내고, 월드에 있는 연결의 준비를 모읍니다.
     */
    class SW_GAME_API MinigameReplicationServer : public NetTableHandler<MinigameReplicationServer, MinigameNetMessage::Table, NetMessageDirection::ToServer>
    {
    public:
        MinigameReplicationServer();

        void initialize( INetPeers* pPeers );
        /**
         * @brief 들어간 하위 레벨을 목록 끝에 더합니다. 짓기를 이미 시작했으면 @p bReleased 다.
         * @param deadline 준비를 기다리는 끝 시각(엔진 시계)입니다.
         * @return 이름이 받을 수 없는 글이거나, 이미 있거나, 목록이 찼으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool addEntry( string_view name, const SubLevelPlacement& placement, bool bReleased, MonotonicNanoseconds deadline );
        /** @brief 나온 하위 레벨을 뺍니다. 없으면 할 일이 없습니다. */
        void removeEntry( string_view name );
        /** @brief 월드에 있는 연결이 모두 답했거나 기다림이 끝났으면 true 입니다. */
        [[nodiscard]] bool isReady( string_view name, MonotonicNanoseconds now ) const;
        /** @brief 짓기를 시작했다고 알립니다. */
        void releaseEntry( string_view name );
        /** @brief 목록이 바뀌었으면 모두에게, 새로 들어온 연결에는 늘 보냅니다(게임 스레드). */
        void update();

        NetHandleResult receive( NetMessageKey<MinigameNetReadyMessage>, const NetMessageContext& context, const MinigameReadyBody& body );
        void            onPeerEnteredWorld( int32 connectionID ) override;
        void            onPeerLeftWorld( int32 connectionID ) override;

        const vector<MinigameNetEntry>& getEntries() const { return _listEntry; }

    private:
        /** @brief 이름이 @p name 인 항목의 차례입니다(`_listEntry` · `_listBarrier` 공통). 없으면 빈 값입니다. */
        [[nodiscard]] optional<size_t> findEntryIndex( string_view name ) const;

    private:
        vector<MinigameNetEntry> _listEntry;
        vector<NetPeerBarrier>   _listBarrier; ///< 항목 하나의 준비(`_listEntry` 와 같은 차례)
        NetJoiningPeers          _joining;     ///< 지난 보내기 뒤 월드에 들어온 연결(목록을 비었어도 한 번 받는다)
        NetMessageWriter         _writer;
        INetPeers*               _pPeers;
        IDAllocator<uint32>      _entryIDAllocator;
        uint8                    _bChanged; ///< 목록이 마지막으로 보낸 뒤 바뀌었다
    };
} // namespace sw
