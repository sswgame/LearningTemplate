/**
 * @file PairedAnimationReplicationClient.h
 * @brief 페어드 애니메이션 복제의 클라이언트 쪽입니다 — 서버가 보낸 세션 상태로 같은 페어드 애니메이션을 틀고 끝낸다(메시지 표 · 선 상태는 `PairedAnimationReplicationServer.h`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationDef.h"
#include "Engine/World/Character/PairedAnimation/PairedAnimationSession.h"

#include "Game/Framework/Kits/Feature/Network/NetPairedAnimation/PairedAnimationReplicationServer.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class INetPeers;
    class PairedAnimationSystem;
    class SceneIterationKey;
    class SkeletalAnimatorComponent;

    /**
     * @class PairedAnimationReplicationClient
     * @brief 클라이언트 쪽 — 받은 상태로 세션을 복원하고, 끝 메시지에 중단합니다. 메시지는 게임 프레임 앞(`NetSessionSubsystem::update`, 게임 스레드 · 틱 밖)에서 받습니다.
     * @code
     *     client.initialize( &host, &manager, key ); // key: 넷 세션 컴포넌트의 시작 훅이 넘긴 열쇠
     *     _subscription = router.registerHandler( &client );
     * @endcode
     */
    class SW_KIT_API PairedAnimationReplicationClient : public NetTableHandler<PairedAnimationReplicationClient, NetPairedAnimationMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        PairedAnimationReplicationClient();

        /** @brief @p pManager 의 씬 오브젝트를 번호표(`NetObjectTableSubsystem::captureGameObjects`)에 잡고 시작합니다. 연결 창구는 받기만 해서 쓰지 않는다(세션 컴포넌트의 `startReplicationSession` 이 서버 · 클라이언트에 같은 인자를 넘긴다). */
        void initialize( INetPeers* pHost, GameObjectManager* pManager, const SceneIterationKey& key );

        // 표의 메시지
        NetHandleResult receive( NetMessageKey<NetPairedAnimationSessionStateMessage>, const NetMessageContext& context, const PairedAnimationSessionStateBody& body );
        NetHandleResult receive( NetMessageKey<NetPairedAnimationSessionEndMessage>, const NetMessageContext& context, const PairedAnimationSessionEndBody& body );
        /** @brief 보류의 열쇠는 세션 번호다 — 같은 세션의 상태 · 끝끼리 순서를 지킨다. */
        uint64 getHoldKey( NetMessageKey<NetPairedAnimationSessionStateMessage>, const PairedAnimationSessionStateBody& body ) const { return body._sessionID; }
        uint64 getHoldKey( NetMessageKey<NetPairedAnimationSessionEndMessage>, const PairedAnimationSessionEndBody& body ) const { return body._sessionID; }

        const PairedAnimationReplicationStats& getStats() const { return _stats; }

    private:
        /**
         * @brief 복제 상태로 세션을 복원합니다(게임 스레드, 틱 밖). 받은 메시지와 롤백(되감은 뒤 소유 상태)이 함께 씁니다.
         * @details 같은 id 가 재생 중이면 먼저 중단하고 복원한다(서버 상태가 기준). 에셋을 읽지 못하면 `AssetNotLoaded`, 역할 수가 에셋과 다르면 `InvalidSnapshot`,
         *          번호의 오브젝트가 없으면 `ParticipantMissing` 이고 모두 오류를 남긴다. 그 밖은 `PairedAnimationSystem::restoreSession` 의 결과다.
         *          에셋이나 참가자의 클립을 아직 읽는 중이면 오류 없이 `ParticipantNotReady` 다 — 메시지는 라우터가 보류했다가 다시 준다(`NetHeldMessageDesc`).
         */
        [[nodiscard]] PairedAnimationStartResult applyState( const PairedAnimationNetState& state );

    private:
        /**
         * @brief 마지막으로 요청한 세션 정의입니다(씬이 미리 읽지 않은 것을 서버가 보냈을 때 워커가 읽는다).
         * @details 캐시의 표가 약한 참조라, 다시 받은 메시지가 읽은 값을 찾도록 쥔다. 하나씩 읽는다 — 읽는 동안 온 다른 에셋의 세션도 보류로 기다린다.
         */
        SharedAssetHandle<PairedAnimationDef> _defLoad;
        PairedAnimationReplicationStats       _stats;
        GameObjectManager*                    _pManager;
    };
} // namespace sw
