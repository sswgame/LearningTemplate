/**
 * @file ShooterNetPawnComponent.h
 * @brief 슈터 플레이어 몸의 네트워크 이동입니다 — 서버 권위 + 내 폰만 예측 · 재조정 + 보정 녹이기.
 * @details 이 컴포넌트의 월드에 넷 링크(`SceneNetContextSubsystem` — 전역 세션 또는 가상 서버 하니스 월드가 올린다)가 올라 있을 때만 일한다. 혼자 하는 게임에서는 아무것도 하지 않아 몸 이동이 예전처럼 프레임마다 돈다.
 *          고정 틱(`_netTickInterval`)으로 돈다 — 예측과 서버 시뮬레이션이 같은 걸음 크기여야 재조정이 맞는다. 켜지면 몸 이동을 네트워크 몫으로 돌린다(`setNetDriven`).
 *          선의 입력은 폰 의도(`ControlIntent`) 하나다(언리얼 `PlayerController` → 서버 RPC · 유니티 Netcode `ICommandData` 자리). 예전의 자기 입력 바이트(이동 · 달리기 · 점프)는 지웠다 —
 *          사격 · 무기 버튼과 시선이 몸 이동과 같은 길로 서버에 닿는다.
 *          - 서버: 접속마다 몸 하나다(언리얼 DM 의 접속마다 폰 · 유니티 NGO 플레이어 프리팹). 자리 0 은 씬의 플레이어 몸이고 나머지 자리(`_guestSpawns`)는 접속이 앉을 때 그 몸의 설정을 옮겨
 *            세우고 나가면 거둔다(`ServerPawn`). 걸음 · 스폰은 남의 오브젝트라 모두 틱 뒤(게임 스레드)에 한다. 틱마다 자리의 연결에서 다음 입력 틱을 꺼내
 *            (`ReplicationServer::popNextIntent`, 온 만큼 흐른 시간의 몫 안에서 — 오지 않았으면 그 자리) `ShooterBodyMovementComponent::simulate` 로 움직이고, 상태를 소유자 상태(그 입력 틱과 한 쌍)와
 *            복제 객체로 싣는다. 꺼낸 의도는 원격 조종자(`RemoteControllerComponent`)에도 넣어 폰의 시선 · 감시 값이 그 의도를 따른다(사격 · 무기는 걸음이 한다). 복제 객체 자리는 관심 영역 정책(`InterestReplicationPolicy`)에 알린다.
 *          - 클라이언트: 틱마다 폰 의도를 보내고(`ReplicationClient::sendIntent`) 바로 같은 함수로 예측한다(`ClientPrediction::record`).
 *            새 소유자 상태가 오면 그 입력 틱의 기록과 비교해(`reconcile`) 다르면 남은 입력을 다시 시뮬레이션하고, 보정 전후 자리 차이를 `PredictionSmoother` 로 녹인다.
 *            발동은 한 프레임의 사건이다 — 입력 틱이 없던 프레임의 사건을 프레임마다 모아 다음 입력 틱에 싣는다(사건이 자기 시선 · 보던 시각을 든다).
 *          이동과 발동은 명령 하나의 한 걸음이다 — 서버 · 예측 모두 이동한 자리에서 바로 무기 · 근접을 판정한다(`ShooterPlayerComponent::stepNetCommand`). 합친 폰 의도로 쏘지 않는다.
 *          명중은 서버가 정한다(랙 보정). 서버는 틱마다 산 적의 자리를 기록하고(`LagCompensationHistory`), 서버의 플레이어가 쏘면 발동이 들고 온 보던 서버 틱
 *          (`ControlTrigger::getViewTick`, 서버가 자른 값)으로 되감아 명중을 본다(`raycastRewound`). 히트박스(래그돌 바디, 히트 존 배율)는 바디마다 과거 자세에서 지금 자세로 광선을 옮겨 묻는다(포즈까지 되감는다).
 *          판정 결과(맞힌 발 수 · 체력)는 소유자 상태에 실어 클라이언트 HUD 가 서버의 값을 보인다(`ShooterPlayerComponent::applyServerReport`).
 *          근접은 주장을 확인한다. 클라이언트가 예측 스윕으로 맞힌 적을 의도 입력에 주장으로 싣고(`queueMeleeClaim`), 서버는 그 입력을 처리한 프레임의 자기 스윕 기록(`MeleeSweepHistory`)과
 *          클라이언트가 보던 틱으로 되감은 적 자리를 맞춰 인정하면 맞음을 전달한다. 휘두르지 않은 주장은 기록이 없어 거절된다.
 *          남의 몸도 복제 객체로 복제한다 — 클라이언트는 자기 것이 아닌 몸(`ShooterPawnNetState`)을 보간해 몸 프리팹의 모습에 둔다. 다른 플레이어도 서버의 랙 보정 기록(캡슐)으로 맞고, 쓰러지면 잠시 뒤
 *          자기 자리에서 다시 태어난다. 매치는 정해진 횟수(`ShooterGameModeComponent::getMatchDownLimit`)만큼 쓰러진 사람의 판을 끝낸다(점수는 계정마다).
 *          적은 복제 객체로 복제한다 — 서버가 산 적을 틱마다 싣고(자리는 관심 영역 정책에 알린다), 클라이언트의 감독이 받은 것을 보간해 복제 모습으로 그린다(`collectReplicatedEnemies`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/vector.h"

#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/World/Character/Hit/MeleeSweepHistory.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/ClientPawnPrediction.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/LagCompensationHistory.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/RemotePawnTable.h"
#include "Game/Framework/Kits/Feature/Network/NetClientServer/ServerPawnSlot.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/ScopedMovingPlatformPose.h"
#include "Game/Samples/Hub/Moderation/HubSessionKickServer.h"
#include "Game/Samples/Hub/Network/HubNetIDs.h"
#include "Game/Samples/Hub/Network/HubPawnNetSession.h"
#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterMatchState.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterHitResult;
    struct Ray;
    struct ShooterAvatarPose;

    class GameObject;
    class GameObjectManager;
    class INetPeers;
    class NetMessageRouter;
    class PawnComponent;
    class RemoteControllerComponent;
    class ShooterPlayerComponent;

    /**
     * @brief 적 하나의 복제 객체 상태입니다. 칸 선언(`Replicated` · 범위 · `Step`)이 곧 바이트다 — 쓰기 · 읽기 짝을 손으로 맞추지 않는다(`ReplicatedLayout`).
     * @details 양자화는 범위 + 간격(`Step`)이고 비트 수는 그 둘에서 나온다 — 언리얼 Iris 의 범위 양자화 실수 서술자(범위 + 비트 수)와 같은 자리이되, 간격을 적어 정밀도가 단위(m · 라디안)로 읽힌다.
     *          자리 · 요는 클라이언트 보간 모습에만 쓰므로 양자화한다(명중은 서버의 랙 보정 기록이 정한다). 칸을 바꾸면 와이어 버전이 바뀐다(`HubGame::onRegisterReplicatedTypes`).
     */
    REFLECT()
    struct ShooterEnemyNetState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -4096, Max = 4096, Step = 0.01 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 발(m, 1 cm 간격)

        PROPERTY( Replicated, Min = -3.2, Max = 3.2, Step = 0.001 )
        float32 _yaw{ 0.0f }; ///< 라디안. 쓰는 쪽이 [-π, π] 로 감는다

        PROPERTY( Replicated, Min = 0, Max = 4 )
        uint8 _phase{ 0 }; ///< `ShooterEnemyPhase`(Rising ~ Dying). 끝 값은 cpp 의 static_assert 가 열거와 맞춘다

        PROPERTY( Replicated )
        uint8 _typeIndex{ 0 }; ///< 적 종류(`ShooterGameModeComponent::kEliteTypeIndex` 는 정예)

        PROPERTY( Replicated )
        uint32 _appearanceSeed{ 0 };

        PROPERTY( Replicated )
        uint8 _teleportCount{ 0 }; ///< 순간 이동 번호 — 다른 두 표본은 잇지 않는다(`NetSampleRatio`)

        PROPERTY( Replicated, Min = 0, Max = 100000, Step = 0.1 )
        float32 _health{ 0.0f }; ///< 산 적만 싣는다 — HP 바와 감시 값이 읽는다(피해는 서버가 정한다)

        PROPERTY( Replicated, Min = 1, Max = 100000, Step = 0.1 )
        float32 _maxHealth{ 1.0f };
    };

    /** @brief 플레이어 몸 하나의 복제 객체 상태입니다(남에게 보이는 모습). 보간해 그리기만 하므로 양자화한다 — 판정은 서버의 랙 보정 기록이 한다. */
    REFLECT()
    struct ShooterPawnNetState
    {
        REFLECT_BODY();

        PROPERTY( Replicated, Min = -4096, Max = 4096, Step = 0.01 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 발(m, 1 cm 간격) — `_floorNumber` 가 0 이면 절대, 아니면 그 바닥 기준이다

        PROPERTY( Replicated, Min = -3.2, Max = 3.2, Step = 0.001 )
        float32 _yaw{ 0.0f }; ///< 보는 요(라디안, 바닥 위면 바닥 기준). 쓰는 쪽이 [-π, π] 로 감는다

        PROPERTY( Replicated, Min = 0, Max = 2 )
        uint8 _weaponIndex{ 0 }; ///< 무기 슬롯. 범위는 cpp 의 static_assert 가 `ShooterPlayerComponent::kWeaponCount` 와 맞춘다

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bAlive{ SW_TRUE };

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bOnGround{ SW_TRUE };

        PROPERTY( Replicated )
        uint8 _teleportCount{ 0 }; ///< 순간 이동 · 다시 태어남 번호 — 다른 두 표본은 잇지 않는다(`NetSampleRatio`)

        PROPERTY( Replicated )
        uint8 _hitReactionCount{ 0 }; ///< 맞은 횟수의 아래 8 비트(`ShooterPlayerComponent::getHitReactionCount`). 받는 쪽 몸은 보는 동안 이 수가 바뀌면 움찔한다(처음 본 값은 기준이다)

        PROPERTY( Replicated, Min = 0, Max = 8 )
        uint8 _floorNumber{ 0 }; ///< 디딘 움직이는 바닥의 번호(`ShooterGameModeComponent::tryComputeFloorPose`, 0 이면 없다). 받는 쪽은 자기 화면의 바닥에 얹는다

        // 발사 횟수 대신 시간을 싣는다 — 받는 쪽이 사건을 세는 상태 없이 자기 몸과 같은 식(`ShooterPlayerComponent::computeWeaponKick`)에 넣는다(`NetSampleRatio::interpolateElapsed`).
        // 상한(1 초)은 사격 동작 · 반동이 끝나는 시간(0.2 초)보다 넉넉히 길다 — 그 뒤의 값은 읽는 곳이 없어 쓸 때 상한으로 잘린다(`Step` 칸).
        PROPERTY( Replicated, Min = 0, Max = 1, Step = 0.005 )
        float32 _timeSinceShot{ 1.0f }; ///< 마지막으로 쏜 뒤 지난 시간(초, 5 ms 간격). 기본값은 쏜 적 없음이다
    };

    /**
     * @brief 받는 클라이언트가 조종하는 몸의 소유자 상태입니다 — 걸음 상태와 서버 판정 결과(맞힌 발 수 · 처치 수 · 체력)를 한 선언으로 싣는다.
     * @details 예전에는 걸음 상태 뒤에 두 값을 손으로 이어 쓰고 읽었다(순서가 어긋나도 컴파일됐다). 체력은 HUD 가 서버 값을 그대로 보이므로 양자화하지 않는다.
     */
    REFLECT()
    struct ShooterOwnerNetState
    {
        REFLECT_BODY();

        PROPERTY( Replicated )
        ShooterMoveState _move{};

        PROPERTY( Replicated )
        uint32 _confirmedHitCount{ 0 };

        PROPERTY( Replicated )
        uint32 _killCount{ 0 }; ///< 서버가 센 이 사람의 처치 수(적 · 다른 플레이어)

        PROPERTY( Replicated )
        uint32 _pawnNetObjectID{ 0 }; ///< 이 사람의 몸 복제 객체 — 클라이언트가 남의 몸과 가린다

        PROPERTY( Replicated, Min = 0, Max = 1 )
        uint8 _bOut{ SW_FALSE }; ///< 매치에서 정해진 횟수만큼 쓰러졌다 — 이 사람의 판이 끝났다

        PROPERTY( Replicated )
        MovingPlatformTickOffset _floorTickOffset{}; ///< 서버가 정한다

        PROPERTY( Replicated, Min = -100000, Max = 100000 )
        float32 _health{ 0.0f }; ///< 범위는 NaN · 무한대를 읽기에서 거절하는 경계다
    };

    /**
     * @class ShooterNetPawnComponent
     * @brief 플레이어 오브젝트에 두는 네트워크 이동입니다. 같은 오브젝트의 `ShooterBodyMovementComponent` · `ShooterPlayerComponent`(감독의 막는 상자)를 씁니다.
     */
    REFLECT( Category = "Shooter", DisplayName = "Shooter Net Pawn", Tooltip = "Server-authoritative body movement with client prediction, reconciliation and correction smoothing" )
    class ShooterNetPawnComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ShooterNetPawnComponent );

        // 번호는 `HubNetTypes`, 범위는 `HubNetIDs` 표에서 받는다(겹침은 표가 컴파일에서 막는다).
        static constexpr uint32           kPawnNetObjectID        = HubNetIDs::kShooterPawnIDs._first;     ///< 자리 0 의 몸 복제 객체 id. 자리 n 의 몸은 이 수 + n 이다
        static constexpr uint32           kMaxSeat                = HubNetIDs::kShooterPawnIDs.getCount(); ///< 한 서버의 자리 상한
        static constexpr uint32           kEnemyNetObjectIDBase   = HubNetIDs::kShooterEnemyIDs._first;
        static constexpr uint32           kGimmickNetObjectIDBase = HubNetIDs::kShooterGimmickIDs._first;
        static constexpr NetObjectTypeID  kPawnTypeID             = HubNetTypes::get<HubNetObjectType::ShooterPawn>();        ///< 플레이어 몸의 복제 객체 타입
        static constexpr NetObjectTypeID  kEnemyTypeID            = HubNetTypes::get<HubNetObjectType::ShooterEnemy>();       ///< 적의 복제 객체 타입
        static constexpr NetObjectTypeID  kOwnerStateSchemaID     = HubNetTypes::get<HubNetObjectType::ShooterOwnerSchema>(); ///< 소유자 상태(`ShooterOwnerNetState`)의 복제 스키마 번호(복제 객체 타입이 아니다)
        static constexpr NetObjectTypeID  kGimmickTypeID          = HubNetTypes::get<HubNetObjectType::ShooterGimmick>();     ///< 기믹 상태 조각 복제 객체(`GimmickSnapshotCodec`)
        static constexpr NetObjectTypeSet kSnapshotTypes{ kPawnTypeID, kEnemyTypeID, kGimmickTypeID };                        ///< 클라이언트(`ReplicationClient`)가 스냅샷에서 받는 번호
        /** @brief 조종을 맡고 아직 입력을 받지 못했다. 클라이언트 입력 틱은 1 부터다. */
        static constexpr uint32 kInputTickUnknown = 0;

        explicit ShooterNetPawnComponent( GameObject& owner );
        ~ShooterNetPawnComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        bool   isActive() const { return _session.getRole() != NetSessionRole::None; }
        bool   isServer() const { return _session.isServer(); }
        bool   isClient() const { return _session.isClient(); }
        uint32 getCorrectionCount() const { return _predictedPawn.getCorrectionCount(); }

        /**
         * @brief 서버의 사격 판정입니다. 발동이 들고 온 보던 시각 @p viewTick 으로 되감아 광선 @p ray 가 맞힌 몸을 찾습니다 — 히트박스 바디마다 광선을 과거 자세에서 지금 자세로 옮겨 실제 바디에 묻습니다.
         * @details 되감은 몸에 닿지 않으면(클라이언트 화면에 그 자리에 없었으면) 지금 자리에 있어도 맞지 않는다. 맞은 바디가 그 몸의 것이 아니면 맞지 않는다.
         *          다른 플레이어의 몸은 되감은 캡슐이 곧 맞음 상자다 — 맞으면 @p outHit 의 오브젝트가 그 몸이다.
         * @param shooter 쏜 몸입니다(그 자리의 연결이 보던 틱으로 되감는다).
         * @param maxDistance 막는 상자 · 바닥까지의 거리입니다.
         * @return 맞았으면 true 이고 @p outHit 에 맞은 바디입니다(거리는 옮긴 광선 기준이며 옮긴 길이와 같은 방향의 값이다).
         */
        [[nodiscard]] bool raycastRewound( const GameObjectManager& manager, const GameObject& shooter, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask, uint64 ignoreObjectID, ControlViewTick viewTick, CharacterHitResult& outHit );
        /** @brief 지금 서버 틱에서 @p viewTick 까지의 틱 수입니다(서버). 날아가는 탄은 쏠 때의 이 값을 비행 내내 쓴다. */
        float64 computeRewindTicks( ControlViewTick viewTick ) const;
        /**
         * @brief `raycastRewound` 의 판정만 합니다 — 지금에서 @p rewindTicks 앞의 몸에 묻고 감시 값은 세지 않습니다. 날아가는 탄이 걸음의 선분마다 부릅니다.
         * @details 쏜 사람의 화면은 남을 늘 같은 지연으로 보므로, 비행 중에도 지연을 고정해야 예측 탄도와 서버 판정이 같은 그림이 된다.
         */
        [[nodiscard]] bool traceRewound( const GameObjectManager& manager, const GameObject& shooter, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask, uint64 ignoreObjectID, float64 rewindTicks, CharacterHitResult& outHit );
        /**
         * @brief 서버의 근접 판정 가운데 다른 플레이어 몫입니다 — 이번 프레임의 칼날(@p previousList → @p currentList 의 점마다, 그리고 지금 칼날)이 닿은 몸을 모읍니다(씬 자리, 틱 뒤 · 게임 스레드).
         * @details 사격과 같은 되감은 캡슐이다(휘두른 클라이언트가 보던 틱). 적은 물리 히트박스(`MeleeHit::sweep`)가 맡으므로 들지 않는다. 같은 몸이 겹쳐 들 수 있다.
         */
        void collectRewoundMelee( const GameObjectManager& manager, const GameObject& shooter, const vector<float3>& previousList, const vector<float3>& currentList, float32 radius, ControlViewTick viewTick, vector<GameObjectHandle>& outTargets ) const;
        /** @brief 몸 @p pawnObject 를 조종하는 계정의 매치 점수를 순위표에 냅니다(서버, 틱 뒤 · 게임 스레드). 판이 끝날 때 플레이어가 부릅니다 — 클라이언트 · 매치가 아닌 판은 아무 일도 없다. */
        void reportMatchScore( const GameObject& pawnObject );
        /** @brief 매치 서버의 판이면 true 입니다(활성 미니게임이 매치이고 이 월드가 서버다). */
        bool isMatchServer() const;
        /** @brief 사람끼리의 피해를 받아도 되면 true 입니다(서버). 매치 서버가 아니면 채널의 PK 규칙을 봅니다. */
        bool isPlayerDamageAllowed( const GameObject& attacker, const GameObject& victim ) const;
        /** @brief 몸 @p pawnObject 를 조종하는 연결이 있으면 true 입니다(서버). */
        bool hasController( const GameObject& pawnObject ) const;
        /** @brief 판을 두는 몸을 모읍니다 — 서버는 연결이 조종하는 몸들(하나도 없으면 씬의 몸), 그 밖에는 씬의 몸 하나입니다. */
        void collectPlayerObjects( vector<GameObjectHandle>& outObjects ) const;
        /** @brief 서버 — 접속이 조종 중인 몸마다 `visit( 연결 번호, 몸 오브젝트 )` 를 부릅니다. 나간 자리는 빼고, 클라이언트에는 자리가 없습니다. */
        template <typename TVisit>
        void forEachConnectedPawn( TVisit&& visit ) const
        {
            for ( const ServerPawn& pawn : _serverPawns )
            {
                if ( pawn.hasConnection() && pawn._bLeft == SW_FALSE )
                    visit( pawn._connectionID, pawn._object );
            }
        }
        /** @brief 지금 보이는 남의 몸 수입니다(클라이언트). */
        FUNCTION( Watch = "Shooter.RemotePawnCount", Tooltip = "Other players' bodies this client sees" )
        uint32 getRemotePawnCount() const { return static_cast<uint32>( _remotePawnTable.getCount() ); }
        /** @brief 자기 몸이 디딘 움직이는 바닥의 번호입니다(클라이언트, 0 이면 없다). */
        FUNCTION( Watch = "Shooter.FloorNumber", Tooltip = "Number of the moving floor the own body stands on (0 none)" )
        int32 getFloorNumber() const { return _floor.getNumber(); }
        /** @brief 움직이는 바닥 위에 보이는 첫 남의 몸이 디딘 바닥의 번호입니다(0 이면 없다). */
        FUNCTION( Watch = "Shooter.RemoteFloorNumber", Tooltip = "Number of the moving floor another player is shown standing on (0 none)" )
        int32 getRemoteFloorNumber() const { return findRemoteFloor().getNumber(); }
        // 바닥 기준 자리의 감시 값입니다. 두 클라이언트 시나리오가 `<Record>` 로 남기고 `Scripts login-connect-session match` 가 견준다. 바닥 위가 아니면 값이 없다.
        FUNCTION( Watch = "Shooter.FloorX", Tooltip = "Own body's X on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorX() const { return _floor.findX(); }
        FUNCTION( Watch = "Shooter.FloorZ", Tooltip = "Own body's Z on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorZ() const { return _floor.findZ(); }
        FUNCTION( Watch = "Shooter.RemoteFloorX", Tooltip = "Another player's shown X on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorX() const { return findRemoteFloor().findX(); }
        FUNCTION( Watch = "Shooter.RemoteFloorZ", Tooltip = "Another player's shown Z on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorZ() const { return findRemoteFloor().findZ(); }
        /** @brief @p from 에서 가장 가까운 남의 몸의 발입니다(클라이언트). 보이는 남이 없으면 비어 있습니다. */
        optional<AbsolutePosition> findNearestRemotePawn( const AbsolutePosition& from ) const;
        /**
         * @brief 남의 몸 @p netObjectID 가 화면 시각에 따를 자세입니다(클라이언트) — 앞뒤 스냅샷을 보간하고, 바닥 위의 몸은 이 화면의 바닥에 얹습니다. 읽기만 해서 몸(`ShooterViewComponent`)이 제 틱에서 부릅니다.
         * @details 사격은 복제받은 발사 뒤 시간을 이 화면 플레이어의 반동 식(`ShooterPlayerComponent::computeWeaponKick`)에 넣어 자기 몸과 같은 값을 낸다.
         * @return 그 시각에 없거나, 내 몸이거나(내 몸을 알기 전 포함), 디딘 바닥을 이 화면에서 아직 찾지 못했으면 false 이고 @p outPose 는 그대로입니다.
         */
        [[nodiscard]] bool tryComputeRemotePose( uint32 netObjectID, ShooterAvatarPose& outPose ) const;
        /** @brief 입력 틱 @p commandTick 의 예측 스윕이 맞힌 적을 다음 입력에 실어 서버로 주장합니다(클라이언트, 틱 뒤). */
        void queueMeleeClaim( uint32 enemyNetObjectID, uint32 commandTick );
        /** @brief 입력에 실어 보낸 맞음 주장 수입니다(클라이언트). */
        uint32 getSentClaimCount() const { return _sentClaimCount; }
        /** @brief 인정한 맞음 주장 수입니다(서버). */
        uint32 getConfirmedClaimCount() const { return _confirmedClaimCount; }
        /** @brief 거절한 맞음 주장 수입니다(서버 — 기록에 그 휘두름이 없거나 표적이 칼날 밖이거나 표적이 사라졌다). */
        uint32 getRejectedClaimCount() const { return _rejectedClaimCount; }
        /** @brief 렌더 시각의 적을 모읍니다(클라이언트 — 앞뒤 스냅샷을 보간한다). */
        void collectReplicatedEnemies( vector<ShooterReplicatedEnemy>& outEnemies ) const;
        /** @brief 랙 보정으로 판정한 광선 수입니다(서버). */
        uint32 getRewoundShotCount() const { return _rewoundShotCount; }
        /** @brief 되감아 맞힌 광선 수입니다(서버). */
        uint32 getRewoundHitCount() const { return _rewoundHitCount; }
        /** @brief 날아가는 탄이 되감은 몸에 맞았음을 셉니다(서버). */
        void recordRewoundBulletHit() { ++_rewoundBulletHitCount; }
        /** @brief 날아가는 탄이 되감은 몸에 맞은 수입니다(서버). */
        uint32 getRewoundBulletHitCount() const { return _rewoundBulletHitCount; }
        /** @brief 마지막 판정이 되감은 서버 틱 수입니다(서버). 클라이언트의 보간 지연 + 왕복 지연만큼입니다. */
        float64 getLastRewindTicks() const { return _lastRewindTicks; }

        /** @brief 두 상태가 같다고 볼 만큼 가까운가입니다(재조정 판정 — 자리 `HubPawnNetSettings::_reconcileTolerance` 안, 땅 여부가 같음). */
        bool isClose( const ShooterMoveState& left, const ShooterMoveState& right ) const;

    private:
        /** @brief 한 자리가 확인을 기다리는 맞음 주장의 상한입니다. 넘는 주장은 거절한다(보내는 쪽이 줄을 늘릴 수 없다). */
        static constexpr size_t kMaxPendingClaim = 64;

        /** @brief 서버 — 자리 하나입니다(몸 · 원격 조종자 · 연결 · 바닥 틱은 `ServerPawnSlot`). 자리 0 의 몸은 씬의 플레이어, 나머지는 접속이 앉을 때 세운 오브젝트다. */
        struct ServerPawn : ServerPawnSlot
        {
            vector<MeleeHitClaim>            _pendingClaims{};            ///< 확인을 기다리는 맞음 주장 — 그 걸음 안팎의 입력을 모두 처리한 뒤 본다
            KeyedRingBuffer<float64>         _viewTickByInput{};          ///< 입력 틱마다 클라이언트가 보던 서버 틱(서버가 자른 값)
            optional<uint32>                 _lastInputTick{};            ///< 이번 서버 틱에 꺼낸 마지막 입력 틱
            uint64                           _accountID{ 0 };             ///< 조종 연결의 주체(접속 티켓의 계정, 0 이면 없다)
            uint64                           _leftAccountID{ 0 };         ///< 나간 계정 — `finishLeftPlayer` 가 점수 · 빈 자리를 처리한다
            uint32                           _nextInputTick{ 0 };         ///< 마지막으로 꺼낸 입력 틱의 다음(`kInputTickUnknown` 이면 아직)
            uint8                            _bLeft{ SW_FALSE };          ///< 연결이 떠났고 나감 처리를 기다린다(그 사이 새 연결을 앉히지 않는다)
            uint8                            _bBodyRequested{ SW_FALSE }; ///< 이 연결의 몸 · 원격 조종자를 세워 봤다(실패해도 되풀이하지 않는다)
            uint8                            _bScoreReported{ SW_FALSE }; ///< 이 계정의 매치 점수를 냈다(한 사람에 한 번)
            optional<ShooterMatchPlayerSlot> _restore{};                  ///< 다시 들어온 사람의 저장 기록 — 몸이 서면 되돌린다

            /** @brief 새 연결을 앉힐 수 있는 자리인가입니다(조종자가 없고 나감 처리를 기다리지 않는다). */
            bool isFreeSeat() const { return _connectionID < 0 && _bLeft == SW_FALSE; }
        };

        /** @brief 클라이언트 — 남의 몸 모습 하나입니다. */
        struct RemotePawn
        {
            GameObjectHandle  _object{};
            AbsolutePosition  _position{};
            PawnBasedPosition _floor{}; ///< 그린 자리가 디딘 바닥과 그 바닥 기준 자리
            uint32            _netObjectID{ 0 };
            uint8             _weaponIndex{ 0 };
            uint8             _bArmed{ SW_FALSE }; ///< 몸의 손에 무기 아이템을 쥐였다
        };

        /** @brief 움직이는 바닥 위에 보이는 첫 남의 몸의 바닥 자리입니다. 없으면 바닥 밖입니다. */
        PawnBasedPosition findRemoteFloor() const { return PawnBasedPosition::findFirstRider( _remotePawnTable.getEntries() ); }

        /** @brief 의도 하나로 몸을 한 걸음 옮깁니다(서버). 디딘 바닥은 @p fromFloorTick(앞 명령의 바닥 틱) 자세에서 @p floorTick 자세로 싣습니다. */
        void stepMovement( ShooterBodyMovementComponent& movement, const ShooterGameModeComponent& gameMode, int64 fromFloorTick, int64 floorTick, const ControlIntent& intent );
        /** @brief 클라이언트의 이번 프레임 걸음들과 남의 몸 · 화면 시각입니다(틱 뒤 · 게임 스레드) — 서버와 같은 자리에서 같은 순서로 돈다. */
        void runClientFrame( GameObjectManager& manager );
        void stepClient( GameObjectManager& manager, ShooterBodyMovementComponent& movement, const ShooterGameModeComponent& gameMode );
        // 서버(틱 뒤 · 게임 스레드 — 여러 몸을 옮기고 세우고 거둔다)
        void runServerFrame( GameObjectManager& manager );
        void stepServer( GameObjectManager& manager, INetPeers& peers, const ShooterGameModeComponent& gameMode );
        /** @brief 끊긴 연결의 자리를 비우고 새 연결을 빈 자리에 앉힙니다. */
        void assignSeats( GameObjectManager& manager, INetPeers& peers );
        /** @brief 지난 실행의 경기 상태를 한 번 읽습니다. 아직 읽는 중이면 false 입니다(사람을 앉히지 않는다). 저장 창구가 없는 서버는 늘 true 입니다. */
        bool loadMatchState();
        /** @brief 방금 앉은 자리에 @p accountID 의 저장 기록을 겁니다. 경기가 다르면 버립니다. */
        void takeMatchRestore( ServerPawn& pawn, uint64 accountID );
        /** @brief 저장할 때가 됐으면 저장합니다(주기 · 점수 제출 · 사람이 나감). */
        void updateMatchSave( const GameObjectManager& manager );
        /**
         * @brief 앉은 사람과, 같은 경기에서 아직 돌아오지 않은 사람의 기록을 저장합니다. 남길 사람이 없으면 저장을 지웁니다.
         * @param leftMatchID 사람이 나가서 부르는 저장이면 그 사람의 경기입니다. 없으면(주기 · 종료 저장) 앉은 사람이 없을 때 지난 저장을 그대로 둡니다(수명이 새로 늘지 않는다).
         */
        void saveMatchState( const GameObjectManager& manager, optional<uint64> leftMatchID = nullopt );
        /** @brief 서버 키트가 내려가기 직전의 마지막 저장입니다(그 뒤에는 저장 창구가 없다). */
        void saveMatchBeforeWithdraw();
        void stepServerPawn( GameObjectManager& manager, ServerPawn& pawn, const ShooterGameModeComponent& gameMode );
        /** @brief 몸의 복제 객체 · 관심 자리를 싣습니다(`endTick` 앞). 판을 두지 않는 몸은 싣지 않습니다. */
        void publishPawnStates( const GameObjectManager& manager );
        /** @brief 이번 틱에 입력이 온 자리에 소유자 상태를 보냅니다(`endTick` 뒤). */
        void sendOwnerStates( const GameObjectManager& manager );
        /** @brief 나간 자리를 정리하고 새로 앉은 자리의 몸 · 원격 조종자를 세웁니다. */
        void syncServerPawnList( GameObjectManager& manager );
        /** @brief 자리 @p seatIndex 의 몸을 씬의 플레이어 설정으로 세웁니다. 세우지 못하면 오류를 남기고 빈 핸들입니다. */
        GameObjectHandle spawnServerBody( GameObjectManager& manager, size_t seatIndex ) const;
        /** @brief 자리의 폰을 원격 조종자에게 넘깁니다(있던 조종자면 새 연결이 이어 맡는다). */
        void possessRemote( GameObjectManager& manager, ServerPawn& pawn ) const;
        /** @brief 나간 사람의 판을 끝냅니다 — 점수를 내고, 빈 자리를 맡기고, 몸을 거두거나 처음으로 되돌립니다. 매치에 아무도 남지 않았으면 판을 처음부터 다시 엽니다. */
        void finishLeftPlayer( GameObjectManager& manager, size_t seatIndex );
        bool hasConnectedPlayer() const;
        /** @brief 판을 두는 자리입니다 — 연결이 조종하거나, 아무도 없는 서버의 씬 몸이다. */
        bool isPlaying( const ServerPawn& pawn ) const;
        /** @brief 바닥 틱 @p floorTick 의 바닥 시계 시각(초 — 시간 위치)입니다 — 서버 · 예측 · 랙 보정이 같은 식으로 바닥 자세를 묻는다. */
        float64           computeFloorTime( int64 floorTick ) const { return MovingPlatformTickOffset::toSeconds( static_cast<float64>( floorTick ), _stride ); }
        uint32            makePawnNetObjectID( const ServerPawn& pawn ) const { return kPawnNetObjectID + static_cast<uint32>( &pawn - _serverPawns.data() ); }
        const ServerPawn* findServerPawn( GameObjectHandle object ) const;
        // 클라이언트
        /** @brief 남의 몸 하나의 화면 시각 표본입니다(자세와 표가 적는 것). 몸의 자세 형식을 이 헤더에 들이지 않으려고 cpp 에 정의한다. */
        struct RemotePawnSample;
        /** @brief `tryComputeRemotePose` 의 몸통입니다 — 표(`syncRemotePawnList`)가 적는 무기 슬롯 · 바닥 자리까지 한 번에 냅니다. */
        [[nodiscard]] bool trySampleRemotePawn( uint32 netObjectID, RemotePawnSample& outSample ) const;
        /** @brief 새로 보이는 남의 몸을 세우고 사라진 것을 거두며, 표의 자리 · 무기를 맞춥니다(틱 뒤 · 게임 스레드). 자세는 몸이 제 틱에서 읽는다(`tryComputeRemotePose`). */
        void                            syncRemotePawnList( GameObjectManager& manager );
        void                            clearRemotePawnList( GameObjectManager& manager );
        const ShooterPlayerComponent*   findPlayer() const;
        ShooterBodyMovementComponent*   findMovement() const;
        const PawnComponent*            findPawn() const;
        const ShooterGameModeComponent* findGameMode() const;
        /** @brief 역할을 놓고 몸을 혼자 하는 길로 되돌립니다(게임 스레드) — 플레이를 마칠 때, 또는 세션이 닫혀 처리기 등록이 풀렸을 때. */
        void stopRole();
        /** @brief 이번 서버 틱의 산 적 · 산 플레이어를 랙 보정 기록에, 적을 복제 객체에 적습니다. */
        void recordBodies( const GameObjectManager& manager );
        /** @brief 기다린 맞음 주장 가운데 그 프레임의 스윕이 기록된 것을 확인합니다. */
        void resolveClaims( GameObjectManager& manager, ServerPawn& pawn );
        /** @brief 매칭에 이 맵의 자리 수를 알립니다 — 넘는 사람을 같은 서버에 배정하지 않는다. */
        void reportSeatCapacity();
        /** @brief 게임 설정의 추방 정책으로 세션 내보내기를 엽니다(투표 · 방장 추방 · 방 단위 재입장 차단). */
        void openSessionKick( INetPeers& peers, NetMessageRouter& router );
        /** @brief 매칭 명단으로 @p callerID 가 @p targetID 가 든 로비 경기의 방장인지 답합니다. 매칭 없는 서버는 false 입니다. */
        bool isSessionOwner( AccountID callerID, AccountID targetID ) const;
        /** @brief 계정 @p accountID 의 매치 점수를 정의의 순위표에 냅니다(서버 권위 제출 — `ILeaderboardScoreSink`). 매치가 아니거나 이미 냈으면 아무 일도 없다. */
        void reportMatchScore( ServerPawn& pawn, const ShooterPlayerComponent& player, uint64 accountID );
        /** @brief 적 @p object 의 히트박스 바디 자세를 지금 물리 씬에서 읽습니다(절대 자리, 에셋 바디 순서). 바디가 아직 없으면 비웁니다. */
        static void collectBodyPoses( const GameObjectManager& manager, const GameObject& object, vector<RigidTransform>& outBodies );
        /** @brief 되감은 적 하나의 바디들에 광선을 물어 가장 가까운 맞음을 찾습니다. */
        [[nodiscard]] static bool         raycastRewoundBodies( const GameObjectManager& manager, const GameObject& object, const LagRecord& past, const Ray& ray, float32 maxDistance, PhysicsLayerMask layerMask,
                                                                vector<PhysicsCastHit3D>& inoutCastScratchList, CharacterHitResult& outHit );
        static RemoteControllerComponent* findRemoteController( const GameObjectManager& manager, const ServerPawn& pawn );
        /** @brief 입력 틱이 없는 프레임의 발동까지 놓치지 않게 이번 프레임 폰 의도의 발동을 모읍니다(클라이언트, 프레임마다). */
        void collectPendingTriggers( const ShooterBodyMovementComponent& movement );
        /** @brief 이 입력 틱에 보낼 의도를 만들고 모은 발동을 비웁니다. 멈춘 몸(입력 초점이 없는 월드)은 시선만 남긴 빈 의도입니다. */
        ControlIntent takeNetIntent( const ShooterBodyMovementComponent& movement );
        /** @brief 바닥 틱 @p floorTick 의 걸음을 냅니다. 모르면(없음) 비웁니다. */
        void computeFloorSteps( const ShooterGameModeComponent& gameMode, optional<int64> floorTick, vector<ShooterFloorStep>& outFloors ) const;
        /** @brief 쏜 몸 @p shooter 가 보던 시각의 다른 몸들입니다(절대 자리). 바닥 위의 몸은 쏜 사람의 화면처럼 그 명령의 바닥에 얹는다. */
        void collectRewoundBodies( const ServerPawn& shooter, float64 seenTick, vector<LagRecord>& outRecords ) const;
        /** @brief 클라이언트가 지금 그리는 바닥 틱입니다(예측 시각). 모르면 없음입니다. */
        optional<int64> findDisplayFloorTick() const;

    private:
        PROPERTY( Category = "Network", DisplayName = "Replication", Tooltip = "Fixed step, correction smoothing and interest area of the pawn replication" )
        HubPawnNetSettings _net;
        PROPERTY( Category = "Network", DisplayName = "Guest Spawns", Units = m, Tooltip = "Feet position of each further player of a server; the scene body is the first seat, so the server seats one more than this list" )
        vector<float3> _guestSpawns{};
        PROPERTY( Category = "Network", DisplayName = "Pawn Hit Height", Min = 0.001, Units = m, Tooltip = "Top of a player's hit capsule above the feet (server rewind)" )
        float32 _pawnHitHeight{ 1.8f };

        PROPERTY( Transient )
        HubPawnNetSession _session;
        PROPERTY( Transient )
        ClientPawnPrediction<ShooterMoveState, ControlIntent> _predictedPawn; ///< 클라이언트 — 자기 몸의 고정 틱 · 발동 · 예측 · 보정
        PROPERTY( Transient )
        vector<uint8> _bytesScratch;
        PROPERTY( Transient )
        vector<MeleeHitClaim> _claims; ///< 클라이언트는 다음 입력에 실을 주장, 서버는 이번 입력에서 꺼낸 주장
        PROPERTY( Transient )
        vector<ServerPawn> _serverPawns; ///< 서버 — 자리마다 하나(자리 0 이 씬의 몸)
        PROPERTY( Transient )
        RemotePawnTable<RemotePawn> _remotePawnTable; ///< 클라이언트 — 보이는 남의 몸
        PROPERTY( Transient )
        vector<int32> _connectionScratchList;
        PROPERTY( Transient )
        vector<LagRecord> _lagScratchList;
        PROPERTY( Transient )
        vector<PhysicsCastHit3D> _rewindCastScratchList; ///< 서버 — 되감은 바디마다 `raycastAll` 결과를 받는 그릇
        PROPERTY( Transient )
        vector<ShooterFloorStep> _floorScratchList;
        PROPERTY( Transient )
        vector<uint32> _enemyNetObjectIDs; ///< 서버 — 지난 틱에 복제한 적(사라지면 관심 영역에서도 뺀다)
        PROPERTY( Transient )
        vector<uint32> _netObjectScratchList;
        PROPERTY( Transient )
        LagCompensationHistory _lagHistory; ///< 서버 — 틱마다 산 적 · 산 플레이어의 자리
        PROPERTY( Transient )
        uint32 _stride; ///< 이 컴포넌트의 틱 하나가 월드의 서버 틱 몇 개인지
        PROPERTY( Transient )
        uint32 _tick; ///< 서버는 월드의 서버 시계에서 낸 시뮬레이션 틱, 클라이언트는 예측한 입력 틱
        PROPERTY( Transient )
        uint32 _pawnNetObjectID; ///< 클라이언트 — 서버가 알려 준 내 몸의 복제 객체(0 이면 아직)
        PROPERTY( Transient )
        uint32 _rewoundShotCount; ///< 서버 — 랙 보정으로 판정한 광선 수
        PROPERTY( Transient )
        uint32 _rewoundHitCount; ///< 서버 — 되감아 맞힌 광선 수
        PROPERTY( Transient )
        uint32 _rewoundBulletHitCount; ///< 서버 — 날아가는 탄이 되감은 몸에 맞은 수
        PROPERTY( Transient )
        float64 _lastRewindTicks; ///< 서버 — 마지막 판정이 되감은 틱 수
        PROPERTY( Transient )
        uint32 _sentClaimCount; ///< 클라이언트 — 보낸 주장 수
        PROPERTY( Transient )
        uint32 _confirmedClaimCount; ///< 서버 — 인정한 주장 수
        PROPERTY( Transient )
        uint32 _rejectedClaimCount; ///< 서버 — 거절한 주장 수
        PROPERTY( Transient )
        PawnBasedPosition _floor; ///< 클라이언트 — 자기 몸이 디딘 바닥과 그 바닥 기준 자리
        PROPERTY( Transient )
        MovingPlatformTickOffset _floorTickOffset; ///< 클라이언트 — 서버가 정해 준 바닥 틱 차이
        PROPERTY( Transient )
        int32 _pendingStepCount; ///< 클라이언트 — 이번 프레임 틱 뒤에 돌 입력 틱 수
        PROPERTY( Transient )
        uint8 _bSeatsReported : 1; ///< 서버 — 자리 수를 매칭에 알렸다
        PROPERTY( Transient )
        uint8                  _bCustomRoom : 1; ///< 서버 — 방 설정을 바꾼 판이다. 점수를 순위표에 내지 않는다
        [[maybe_unused]] uint8 _reserved    : 6;
        PROPERTY( Transient )
        HubSessionKickServer _sessionKick; ///< 서버 — 이 판의 내보내기. 역할을 놓을 때 닫는다
        PROPERTY( Transient )
        ShooterMatchSaveState _matchSave; ///< 서버 — 경기 상태의 저장 · 복구
    };
} // namespace sw
