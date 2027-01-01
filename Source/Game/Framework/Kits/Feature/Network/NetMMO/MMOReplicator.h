/**
 * @file MMOReplicator.h
 * @brief 복제 객체가 수천 개여도 관찰자(플레이어)마다 근처의 중요한 복제 객체를 정해진 바이트 안에서 보냅니다.
 * @details 동작은 세 부분으로 나뉜다.
 *          1. 관심 영역: Core 의 관심 영역 격자(`NetInterestGrid` — XZ 평면 공간 해시)로 근처 복제 객체를 찾는다.
 *             나가는 반경을 들어오는 반경보다 크게 잡아서 경계에서 복제 객체가 들락날락하지 않게 한다(히스테리시스).
 *             해시의 칸은 월드 스트리밍 격자(`StreamingCellGrid`)와 같은 것이다 — `initialize` 가 격자를 받고 칸 크기를 따로 두지 않는다.
 *             서버는 관찰자 둘레의 셀만 올리므로(`feedStreamingSources` → `SceneStreamingSubsystem::setExternalSources`) 나가는 반경이
 *             격자의 로딩 반경보다 크면 보이는 복제 객체가 올라 있지 않은 셀에 있을 수 있다. 그 설정은 `initialize` 가 거절한다.
 *          2. 전송: 틱마다 새로 보이는 복제 객체를 신뢰 메시지 하나에 묶어 전체 상태로 보낸다(Core 가 64 KB까지 조각으로 나눠 전송한다). 갱신은 비신뢰 메시지로 보낸다.
 *             갱신은 전달 통지(`NetSendMode::notified`, 값은 서버 틱)를 달아 보내고, 연결 계층의 패킷 확인이 그 판정을 돌려준다(`onDeliveryNotification`).
 *             클라이언트가 확인 메시지를 따로 보내지 않는다(언리얼의 패킷 ACK · NAK 와 같다).
 *             갱신을 잃은 복제 객체는 우선도와 "바뀜" 가중치를 되돌려서 곧 다시 보낸다.
 *             보이지 않게 된 복제 객체는 조각나지 않는 크기(1 KB)의 메시지 여러 개로 나눠 알리고, 보낸 것만 보이는 목록에서 뺀다.
 *             그래서 신뢰 창이 차도 앞쪽 메시지는 나가고 남은 것은 다음 틱에 보낸다.
 *             새로 보임과 갱신 메시지에는 서버 틱을 싣는다. 클라이언트는 복제 객체마다 마지막으로 적용한 틱보다 오래된 메시지를 버린다.
 *             순서가 뒤바뀐 비신뢰 갱신이 새 상태를 덮어쓰지 않게 하기 위해서이다.
 *          3. 우선도 누적(`NetPrioritizer`): 보이는 복제 객체마다 매 틱 우선도를 쌓는다. 우선도는 정책(거리, 중요도)이 정한다.
 *             예산 안에서 우선도가 큰 순서로 보내고, 보낸 복제 객체의 우선도는 0으로 되돌린 뒤 확인을 기다린다. 잃었으면 우선도를 되돌려 놓는다.
 *             멀거나 변하지 않는 복제 객체도 언젠가는 차례가 오므로 굶지 않는다. 상태가 바뀐 복제 객체는 우선도가 더 빨리 쌓인다.
 *
 *          상태의 크기는 `NetStateDelta::getMaxStateBytes`(엔진 설정)까지이고, 이를 넘는 `setNetObject` 는 받지 않는다. 비신뢰 메시지에 바로 싣는 크기(`NetStateDelta::kMaxInlineBytes`)를
 *          넘는 상태는 갱신이 자리만 싣고(`MMOUpdateBody::_listPosition`), 상태는 바뀔 때만 신뢰 메시지(`NetMMOLargeStateMessage`)로 간다 — 장비칸처럼 늘어나는 상태도 바뀐 조각만 실린다(`NetStateHistory`).
 *          신뢰 순서 채널이라 마지막으로 신뢰로 보낸 판이 곧 받는 쪽의 기준이고 확인 메시지가 필요 없다(언리얼이 큰 묶음을 나눠 보낼 때 신뢰로 바꾸는 자리).
 *
 *          스트리밍 월드(docs/agents/Gameplay.md "스트리밍 · 네트워크")
 *          - 서버: 관찰자마다 스트리밍 소스 하나(위치 · 반경 · 우선순위 — `setObserverStreaming`)이고 서버가 올리는 셀은 그 반경의 합집합이다(`feedStreamingSources`).
 *          - 셀에 놓인 복제 객체(`MMONetObject::_staticID` = 쿠킹된 씬의 파일 id)는 클라이언트가 스폰하지 않고 제 셀 오브젝트에 묶는다(`Bound` · `Unbound` — 언리얼 정적 액터 NetGUID).
 *          - 클라이언트: 새로 보인 복제 객체의 셀이 아직 오르지 않았으면 보류하고 오르면 놓는다(`MMOClientView::setWorld` · `update`). 클라이언트는 셀 상태를 서버에 알리지 않는다 —
 *            서버가 검증해야 할 입력을 만들지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/KeyedRingBuffer.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Math.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetStateDelta.h"
#include "Engine/Network/Session/NetTableID.h"
#include "Engine/World/Scene/Streaming/StreamingCellGrid.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetLiveItemList.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Network/Replication/NetInterestGrid.h"
#include "Foundation/Network/Replication/NetParallelFor.h"
#include "Foundation/Network/Replication/NetPrioritizer.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class INetPeers;
    class Scene;
    class SceneStreamingSubsystem;

    /**
     * @brief 복제 객체 하나의 자리입니다. 갱신 메시지(`NetMMOUpdateMessage`)는 바로 싣지 못하는 큰 상태의 복제 객체를 이것만으로 싣는다.
     * @details 자리 범위는 NaN · 무한대를 거절하는 경계다 — 서버는 `MMOReplicator::setNetObject` 에서 받지 않고, 클라이언트는 깨진 메시지로 본다.
     */
    REFLECT()
    struct MMONetObjectPositionEntry
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _netObjectID{ 0 };

        PROPERTY( Min = -1000000, Max = 1000000 )
        float3 _position{ 0.0f, 0.0f, 0.0f }; ///< 절대 자리(m, 비트 그대로 — `MMONetObject::_position`)
    };

    /** @brief 복제 객체 하나의 자리와 상태 전체입니다. */
    REFLECT()
    struct MMONetObjectUpdateEntry
    {
        REFLECT_BODY();

        PROPERTY()
        MMONetObjectPositionEntry _placement{};

        PROPERTY( MaxCount = NetStateDelta::kMaxWireStateBytes, Min = 0, Max = 255 )
        vector<uint8> _listState{}; ///< `MMONetObject::_listState`
    };

    /** @brief 새로 보임 메시지(`NetMMOEnterMessage`)의 복제 객체 하나입니다 — 갱신 항목에 타입 · 정적 id 가 붙는다. */
    REFLECT()
    struct MMONetObjectEnterEntry
    {
        REFLECT_BODY();

        PROPERTY()
        MMONetObjectUpdateEntry _update{};

        PROPERTY()
        uint32 _typeID{ 0 }; ///< 검증 전 와이어 칸. 받는 쪽은 `MMOClientView` 가 받는 모음(`NetObjectTypeSet::tryFromWire`)으로만 `MMONetObject::_typeID` 로 바꾼다

        PROPERTY()
        uint64 _staticID{ 0 }; ///< `MMONetObject::_staticID`
    };

    REFLECT()
    struct MMOEnterBody
    {
        REFLECT_BODY();

        // MMO 메시지의 목록 상한은 메시지 크기 상한에 항목의 최소 비트가 들어가는 수 이상이라 보내는 쪽은 크기에 먼저 닿는다.
        static constexpr uint32 kMaxEnterCount = 4096; ///< 새로 보임 하나(64 KB)의 복제 객체 수

        PROPERTY()
        uint32 _tick{ 0 }; ///< 서버 틱

        PROPERTY( MaxCount = MMOEnterBody::kMaxEnterCount )
        vector<MMONetObjectEnterEntry> _listNetObject{};
    };

    REFLECT()
    struct MMOLeaveBody
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxLeaveCount = 1024; ///< 사라짐 하나(1 KB)의 복제 객체 수

        PROPERTY( MaxCount = MMOLeaveBody::kMaxLeaveCount )
        vector<uint32> _listNetObjectID{};
    };

    REFLECT()
    struct MMOUpdateBody
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxUpdateCount = 128; ///< 갱신 하나(1 KB)의 복제 객체 수

        PROPERTY()
        uint32 _tick{ 0 }; ///< 서버 틱

        PROPERTY( MaxCount = MMOUpdateBody::kMaxUpdateCount )
        vector<MMONetObjectUpdateEntry> _listNetObject{};

        PROPERTY( MaxCount = MMOUpdateBody::kMaxUpdateCount )
        vector<MMONetObjectPositionEntry> _listPosition{}; ///< 상태가 커서 자리만 싣는 복제 객체. 상태는 `NetMMOLargeStateMessage` 가 나른다
    };

    /** @brief 통째로 실은 큰 상태 하나입니다. */
    REFLECT()
    struct MMOLargeStateEntry
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _netObjectID{ 0 };

        PROPERTY( MaxCount = NetStateDelta::kMaxWireStateBytes, Min = 0, Max = 255 )
        vector<uint8> _listState{};
    };

    /** @brief 마지막으로 신뢰로 보낸 상태에서 바뀐 조각만 실은 큰 상태 하나입니다. */
    REFLECT()
    struct MMOLargeStateDeltaEntry
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _netObjectID{ 0 };

        PROPERTY()
        NetStateDelta _delta{};
    };

    REFLECT()
    struct MMOLargeStateBody
    {
        REFLECT_BODY();

        static constexpr uint32 kMaxStateCount = 128; ///< 첫 항목 말고는 틱 예산(1 KB 까지) 안에서만 더하므로 이 수에 먼저 닿지 않는다

        PROPERTY()
        uint32 _tick{ 0 }; ///< 서버 틱

        PROPERTY( MaxCount = MMOLargeStateBody::kMaxStateCount )
        vector<MMOLargeStateEntry> _listFull{};

        PROPERTY( MaxCount = MMOLargeStateBody::kMaxStateCount )
        vector<MMOLargeStateDeltaEntry> _listDelta{};
    };

    /** @brief MMO 키트의 메시지 표입니다. 종류 · 마스크 · 와이어 버전은 표에서 나온다(`NetMessageTable`). */
    struct NetMMOMessage
    {
        /** @brief 월드 범위 표다 — 복제 객체 id · 서버 틱은 서버 월드의 것이다. */
        using Table = NetWorldMessageTable<NetKitMessageRange::kMMO,
                                           NetMessageBodyDesc<struct NetMMOEnterMessage, 0, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MMOEnterBody>,
                                           NetMessageBodyDesc<struct NetMMOLeaveMessage, 1, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MMOLeaveBody>,
                                           // 서버 → 클라이언트(비신뢰, 전달 통지). 통지 값은 서버 틱이다
                                           NetMessageBodyDesc<struct NetMMOUpdateMessage, 2, NetMessageDirection::ToClient, NetChannelType::Unreliable, MMOUpdateBody>,
                                           // 비신뢰 메시지에 바로 싣지 못하는 상태만 나른다. 새로 보임과 같은 채널이라 그 뒤에 닿는다
                                           NetMessageBodyDesc<struct NetMMOLargeStateMessage, 3, NetMessageDirection::ToClient, NetChannelType::ReliableOrdered, MMOLargeStateBody>>;

        static constexpr uint32 kMaxUnconfirmedTicks = 64; ///< 이만큼 지나도 판정이 없으면 잃은 것으로 본다. 서버 판정 테이블의 크기이기도 하다
    };

    /**
     * @brief 복제 객체 하나입니다.
     * @details 타입 번호는 기본값이 없어 집합체 초기화의 첫 값으로 받는다(`MMONetObject{ typeID }`). 표에서 꺼낸 번호나 와이어 경계에서 검증한 번호만 들어온다.
     */
    struct MMONetObject
    {
        NetObjectTypeID  _typeID;
        vector<uint8>    _listState{};
        AbsolutePosition _position{}; ///< 절대 — 서버와 클라이언트의 월드 원점이 다르다. 씬에 놓을 때 `WorldOrigin::toLocal` 로 옮긴다
        uint32           _netObjectID{ 0 };
        float32          _importance{ 1.0f };          ///< 보스와 다른 플레이어는 크게 잡는다
        uint8            _bAlwaysRelevant{ SW_FALSE }; ///< 반경 밖에서도 보일 후보. 서버 복제기가 `setNetObject` 때 항상 보임 집합에 모으고 정책(`MMOReplicator::IInterestPolicy::isAlwaysRelevant`)이 관찰자마다 거른다. 와이어에는 싣지 않는다
        uint64           _staticID{ 0 };               ///< (집합체 초기화 순서를 지키려 끝에 둔다) 셀에 놓인 복제 객체면 쿠킹된 씬의 파일 id(서버 · 클라이언트가 같은 쿠킹본이라 같다). 0 이면 게임이 스폰하는 동적 복제 객체다. 새로 보임에만 싣는다
    };

    /**
     * @brief 복제 설정입니다. 범위는 칸의 `PROPERTY( Min · Max )` 이고, 벗어난 값은 `MMOReplicator::initialize` 가 오류로 거절합니다(`ConfigRangeUtil`).
     * @details 나가는 반경 >= 들어오는 반경은 칸 사이의 관계라 `initialize` 가 따로 본다. 예전에는 작은 나가는 반경을 조용히 들어오는 반경으로 올렸다(폴백 금지 원칙).
     *          예산의 `Max` 는 `NetConnection::kMaxSingleMessageSize` 상수 이름이라 연결의 한 메시지 상한과 어긋나지 않는다.
     */
    REFLECT()
    struct SW_KIT_API MMOReplicatorDesc
    {
        REFLECT_BODY();
        PROPERTY( Min = 0 )
        float32 _enterRadius{ 60.0f }; ///< 이 안에 들어오면 보이기 시작한다
        PROPERTY( Min = 0 )
        float32 _leaveRadius{ 70.0f }; ///< 이 밖으로 나가야 보이지 않게 된다. `_enterRadius` 이상이어야 한다(히스테리시스)
        PROPERTY( Min = 0 )
        float32 _changedBoost{ 4.0f }; ///< 상태가 바뀐 복제 객체의 우선도 배율
        PROPERTY( Min = 1, Max = NetConnection::kMaxSingleMessageSize )
        int32 _updateBudgetBytes{ 600 }; ///< 관찰자 한 명당 틱마다 보내는 갱신 메시지 바이트(1 ~ `NetConnection::kMaxSingleMessageSize`). 종류 바이트와 틱을 포함한다. 연결 상한이 더 작으면 그 값을 쓴다. 큰 상태(`NetMMOLargeStateMessage`)도 평균 이만큼까지 따로 보낸다
        PROPERTY( Min = 1, Max = MMOEnterBody::kMaxEnterCount )
        int32 _maxEnterPerTick{ 32 }; ///< 한 틱에 새로 보이게 하는 복제 객체 수의 상한. 텔레포트 직후에 몰리지 않게 하며, 신뢰 메시지 하나에 묶고 64 KB를 넘는 나머지는 다음 틱에 보낸다
        PROPERTY( Min = 0, Units = m )
        float32 _maxStreamingRadius{ 0.0f }; ///< `setObserverStreaming` 이 받는 반경의 상한. 0(기본값)이면 관찰자 반경을 바꾸지 못한다 — 쓰는 게임이 Config 데이터로 준다(관찰자 소스 반경은 서버가 올리는 셀 수를 정한다)
    };

    /**
     * @brief 서버 쪽 복제기입니다. 관찰자는 연결과 그 연결이 조종하는 복제 객체이며, 그 복제 객체의 위치가 관심의 중심입니다.
     * @details 받는 메시지는 없다. 갱신(`NetMMOUpdateMessage`)의 전달 판정을 라우터에서 받는다(`getNotifiedTypeMask` · `onDeliveryNotification`).
     *          라우터에 등록하면 연결이 닫힐 때 그 관찰자를 스스로 지운다(`onConnectionClosed`).
     */
    REFLECT( DevReflect )
    class SW_KIT_API MMOReplicator : public INetMessageHandler
    {
    public:
        /**
         * @class IInterestPolicy
         * @brief 관찰자가 어떤 복제 객체를 얼마나 원하는지 정하는 정책입니다. 게임마다 교체합니다.
         * @details 예를 들어 파티원은 항상 보임 후보로 표시하고 같은 파티의 관찰자에게만 보이게 할 수 있다.
         * @warning 복제기에 `setTaskManager` 를 주면 이 함수들이 여러 스레드에서 동시에 불린다. 상태를 바꾸지 말고 읽기만 해야 한다.
         */
        class SW_KIT_API IInterestPolicy
        {
        public:
            IInterestPolicy()          = default;
            virtual ~IInterestPolicy() = default;

            IInterestPolicy( const IInterestPolicy& )            = default;
            IInterestPolicy& operator=( const IInterestPolicy& ) = default;

            /**
             * @brief 항상 보임 후보(`MMONetObject::_bAlwaysRelevant`)가 이 관찰자에게 반경과 상관없이 보여야 하면 true 를 반환합니다.
             * @details 복제기는 후보만 모아 둔 집합(등록 · 해제 때 갱신)에 대해서만 부른다 — 관찰자마다 월드 전체를 훑지 않는다.
             *          기본값은 모든 관찰자에게 true 이다(언리얼 Replication Graph 의 AlwaysRelevant 노드처럼 전역 목록을 그대로 준다).
             *          파티원처럼 관찰자마다 다른 정책은 후보로 표시한 뒤 여기서 연결별로 거른다.
             */
            virtual bool isAlwaysRelevant( int32 /*connectionID*/, const MMONetObject& /*netObject*/ ) const
            {
                return true;
            }
            /** @brief 한 틱에 쌓을 우선도를 반환합니다. 기본값은 중요도 / (1 + 거리 / 10) 입니다. */
            virtual float32 computePriority( int32 /*connectionID*/, const MMONetObject& netObject, float32 distance ) const
            {
                return NetInterestGrid::computeDistancePriority( netObject._importance, distance );
            }
        };

        REFLECT_BODY( DevReflect );

        MMOReplicator();

        uint8                   getMessageRangeBase() const override { return NetMMOMessage::Table::kRangeBase; }
        uint32                  getWireVersion() const override { return NetMMOMessage::Table::computeWireVersion(); } // 받지 않고 보내기만 한다 — 보내는 표의 판을 낸다
        uint16                  getMessageTypeMask() const override { return 0; }
        NetMessageDirectionMask getMessageDirectionMask() const override { return NetMessageDirectionMask{}; }
        uint16                  getNotifiedTypeMask() const override { return NetMMOMessage::Table::makeMask<NetMMOUpdateMessage>(); }
        /** @brief 갱신 하나(값 = 그 틱)의 판정을 그 관찰자의 판정 테이블에 적습니다. 다음 `update` 가 전송 중인 갱신을 판정할 때 읽는다. */
        void onDeliveryNotification( const NetDeliveryNotification& notification ) override;
        void onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override;
        /** @brief 그 관찰자가 본 것을 잊습니다 — 들어온 클라이언트의 화면은 비어 있다(새로 보임부터 다시 보낸다). 관찰자 자체는 게임이 정한 그대로다. */
        void onPeerEnteredWorld( int32 connectionID ) override;
        void onPeerLeftWorld( int32 connectionID ) override;

        /**
         * @brief 호스트, 설정, 월드 격자, 정책을 받아 시작합니다.
         * @details 설정이 범위 밖이거나, 나가는 반경이 들어오는 반경보다 작거나, 격자가 만들어지지 않았거나(`StreamingCellGrid::tryCreate` 를 지나지 않은 기본값),
         *          나가는 반경이 격자의 로딩 반경보다 크면 오류를 남기고 false 를 반환한다. 거절된 복제기는 호스트가 없는 복제기와 같다. `update` 가 아무것도 보내지 않는다.
         *          스트리밍하는 씬은 `SceneStreamingSubsystem::Grid::getCellGrid()` 을, 스트리밍하지 않는 게임은 자기 데이터의 `StreamingCellGridDef` 로 만든 격자를 넘긴다.
         */
        [[nodiscard]] bool initialize( INetPeers* pHost, const MMOReplicatorDesc& settings, const StreamingCellGrid& cellGrid, const IInterestPolicy* pPolicy = nullptr );
        /**
         * @brief 복제 객체를 추가하거나 갱신합니다. 상태가 `NetStateDelta::getMaxStateBytes` 를 넘거나 자리가 선언 범위(`MMONetObjectPositionEntry`) 밖이면 받지 않고 그 복제 객체는 지난 값을 유지합니다.
         *        갈래마다 처음 한 번만 오류를 남기고 그 뒤로는 횟수만 셉니다.
         */
        void setNetObject( const MMONetObject& netObject );
        void removeNetObject( uint32 netObjectID );
        /** @brief 연결 @p connectionID 의 관찰자를 복제 객체 @p netObjectID 로 정합니다. 처음 정한 관찰자의 스트리밍 소스는 격자 로딩 반경 · `Normal` 입니다. */
        void setObserver( int32 connectionID, uint32 netObjectID );
        /**
         * @brief 관찰자의 스트리밍 소스 반경 · 우선순위를 정합니다(언리얼 World Partition 의 플레이어 스트리밍 소스). 서버가 올리는 셀은 관찰자 반경의 합집합입니다.
         * @return 관찰자가 없거나, 반경이 나가는 반경보다 작거나(보이는 복제 객체가 오르지 않은 셀에 있을 수 있다) 설정의 상한(`MMOReplicatorDesc::_maxStreamingRadius`, 0 이면 주지 않은 것)보다 크거나
         *         유한하지 않으면 오류를 남기고 false 이며 지난 값을 둡니다.
         */
        [[nodiscard]] bool setObserverStreaming( int32 connectionID, float32 loadingRadius, Priority priority );
        /** @brief 관찰자를 지웁니다. 연결이 닫히면 라우터를 통해 자동으로 지워지므로, 연결은 두고 관심만 끊을 때 직접 호출합니다. */
        void removeObserver( int32 connectionID );
        /**
         * @brief 관찰자마다 새로 보임, 보이지 않게 됨, 갱신을 보냅니다.
         * @details `setTaskManager` 를 지정했으면 관찰자를 작업 스레드에 나눠 계산한다. 관찰자마다 독립적이므로 결과는 한 스레드로 돌릴 때와 같다.
         *          실행하는 동안 복제 객체와 관찰자를 바꾸면 안 된다. 같은 스레드에서 차례로 호출하면 이 조건이 지켜진다.
         */
        void update( float32 deltaTime );
        /** @brief 관심 영역 계산을 나눠 처리할 작업 스레드 풀을 지정합니다. 게임은 `GameInstanceSubsystem::findSubsystem<TaskSubsystem>()` 를 넘깁니다(작업 풀은 `GameVisible`). nullptr 이면 호출한 스레드에서 처리합니다. */
        void setTaskManager( TaskSubsystem* pTaskManager, uint32 serialThreshold = NetParallelFor::kDefaultSerialThreshold );

        /**
         * @brief 서버의 월드 스트리밍 원점을 관찰자 소스로 정합니다(`collectStreamingSources` → `SceneStreamingSubsystem::setExternalSources`). 서버 게임 코드가 틱마다 `update` 뒤에 부릅니다.
         * @details 원점은 이번 틱의 관찰자 위치(`update` 가 반영한 뒤)여야 한다. 관찰자가 없으면 빈 목록을 넣는다 — 아무 셀도 원하지 않는다(카메라 원점으로 돌아가지 않는다).
         */
        void feedStreamingSources( SceneStreamingSubsystem& streaming );

        /** @brief 그 관찰자에게 지금 보이는 복제 객체 수를 반환합니다. */
        int32 getVisibleCount( int32 connectionID ) const;

    protected:
        /** @brief 받는 종류가 없으므로 라우터는 부르지 않는다. 직접 전달하면 NotMine 이다. */
        NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body ) override;

    private:
        /** @brief 서버가 든 복제 객체와 그 상태의 판입니다. 판은 복제기 전체에서 하나씩 올라 같은 번호면 같은 상태다 — 관찰자마다 상태 바이트를 두지 않고 판만 든다. */
        struct ServerNetObject
        {
            MMONetObject    _netObject;
            NetStateHistory _history{};
            uint64          _revision{ 0 };

            /** @brief 상태를 비신뢰 갱신에 바로 싣지 못하면 true 입니다. */
            bool isLargeState() const { return _netObject._listState.size() > static_cast<size_t>( NetStateDelta::kMaxInlineBytes ); }
        };

        struct VisibleEntry
        {
            uint64 _sentRevision{ 0 };     ///< 클라이언트가 가진 것으로 확인된 판. 신뢰로 보낸 것(새로 보임 · 큰 상태)과 확인된 갱신이 해당한다
            uint64 _inFlightRevision{ 0 }; ///< 보냈지만 아직 확인되지 않은 갱신의 판. 자리만 실었으면 0 이다
            uint64 _baselineRevision{ 0 }; ///< 마지막으로 신뢰로 보낸 판 — 큰 상태의 조각이 이어 붙는 기준이다. 그 뒤에 다른 판을 비신뢰로 보냈으면 받는 쪽이 무엇을 가졌는지 몰라 0 이다
            uint32 _inFlightTick{ 0 };
            uint8  _bInFlight{ SW_FALSE };
        };

        struct Observer
        {
            unordered_map<uint32, VisibleEntry> _mapVisible{};
            NetPrioritizer                      _prioritizer{};            ///< 보이는 복제 객체마다 쌓인 우선도
            NetPrioritizer                      _largeStatePrioritizer{};  ///< 큰 상태를 보내야 하는 복제 객체마다 쌓인 우선도. 자리 갱신이 0 으로 되돌리는 것과 따로 쌓아야 굶지 않는다
            KeyedRingBuffer<uint8>              _updateResult{};           ///< 판정이 난 갱신 틱. 값이 `SW_TRUE` 면 전달, `SW_FALSE` 면 잃음이다. 항목이 없으면 아직 판정이 없다
            int32                               _largeStateDebtBytes{ 0 }; ///< 보낸 큰 상태 가운데 아직 틱 예산으로 갚지 않은 바이트. 남아 있으면 다음 것을 보내지 않는다
            uint32                              _netObjectID{ 0 };
            int32                               _updateBudgetBytes{ 0 };  ///< 이번 update 의 갱신 예산(그 연결의 지금 송신 속도에서). 나눠 실행하기 전에 정하며 워커는 읽기만 한다
            float32                             _streamingRadius{ 0.0f }; ///< 이 관찰자 둘레에서 서버가 올리는 반경. 나가는 반경 이상이다(`setObserverStreaming`)
            Priority                            _streamingPriority{ Priority::Normal };
            uint8                               _bActive{ SW_FALSE };
        };

        /** @brief 작업 스레드 하나가 관찰자를 계산하는 데 쓰는 스크래치 버퍼입니다. 틱마다 다시 사용합니다. */
        struct ObserverScratch
        {
            /** @brief 새로 보일 후보입니다. 복제 객체 테이블은 병렬 본문 동안 읽기만 하므로 찾은 포인터를 이 틱 안에서 다시 찾지 않고 쓴다. */
            struct EnterCandidate
            {
                float32                _distance{ 0.0f };
                uint32                 _netObjectID{ 0 };
                const ServerNetObject* _pNetObject{ nullptr };
            };

            vector<uint32>                 _listLeave{};
            vector<SlotHandle>             _listNear{};    ///< 들어오는 반경 안의 복제 객체와 항상 보이는 복제 객체. 격자 키이며 복제 객체 id 를 담은 SlotHandle 이다
            vector<EnterCandidate>         _listRank{};    ///< (거리, id) 순
            vector<uint32>                 _listOrder{};   ///< 쌓인 우선도 순서
            vector<const ServerNetObject*> _listSent{};    ///< 이번 갱신 · 큰 상태 메시지에 실은 복제 객체
            vector<const ServerNetObject*> _listEnter{};   ///< 이번 틱의 새로 보임 메시지에 실은 복제 객체. 전송이 받아들여져야 보이는 목록에 넣는다
            MMONetObjectUpdateEntry        _updateEntry{}; ///< 갱신 후보를 예산에 대 보는 항목. 못 실은 후보마다 상태 버퍼를 할당하지 않는다
            NetMessageWriter               _messageWriter{};
            uint64                         _sentUpdateCount{ 0 }; ///< 이번 update 에서 이 스크래치를 쓴 스레드가 보낸 갱신 수. update 가 끝나면 합산한다
        };

        void updateObserverRange( uint32 start, uint32 end );
        /** @brief 그 관찰자가 본 것 · 보낸 것을 잊습니다. */
        void clearVisible( int32 connectionID );
        void updateObserver( int32 connectionID, Observer& observer, float32 deltaTime, ObserverScratch& scratch );
        /** @brief 보이지 않게 된 복제 객체를 조각나지 않는 크기(`NetConnection::kMaxSingleMessageSize`)로 쪼개 보내고, 보낸 것만 보이는 목록에서 뺍니다. 못 보낸 복제 객체가 시작하는 `_listLeave` 의 인덱스를 반환합니다. */
        size_t sendLeaves( int32 connectionID, Observer& observer, ObserverScratch& scratch );
        /**
         * @brief 들어오는 반경 안(과 항상 보이는) 복제 객체 중 아직 안 보이는 것을 가까운 것부터 신뢰 메시지 하나로 묶어 보냅니다.
         * @details 틱마다 `_maxEnterPerTick` 과 신뢰 메시지 크기가 상한이다. 전송이 받아들여진 것만 보이는 목록에 넣는다.
         */
        void sendEnters( int32 connectionID, Observer& observer, const float3& center, ObserverScratch& scratch );
        /** @brief 보이는 복제 객체의 우선도를 쌓고 틱 예산 안에서 큰 것부터 비신뢰 갱신으로 보냅니다. `_listLeave` 의 @p pendingLeaveIndex 뒤(못 보낸 사라짐)는 건너뜁니다. */
        void sendUpdates( int32 connectionID, Observer& observer, const float3& center, size_t pendingLeaveIndex, float32 deltaTime, ObserverScratch& scratch );
        /**
         * @brief 마지막으로 신뢰로 보낸 판과 달라진 큰 상태를 신뢰 메시지 하나로 보냅니다. 기준이 있으면 바뀐 조각만, 아니면 통째입니다.
         * @details 상태 하나가 틱 예산보다 클 수 있어 첫 항목은 예산을 넘어도 싣고, 넘긴 만큼은 다음 틱들의 예산으로 갚은 뒤에 이어 보낸다 — 평균 송신량은 틱마다 갱신 예산 하나다.
         *          신뢰 창이 차 거절되면 기록하지 않으므로 다음 틱이 그때의 상태로 다시 보낸다.
         */
        void sendLargeStates( int32 connectionID, Observer& observer, const float3& center, size_t pendingLeaveIndex, float32 deltaTime, ObserverScratch& scratch );
        /** @brief 판정을 기다리는 갱신을 판정 테이블로 정리합니다. 전달됐으면 확인된 판으로 옮기고, 잃었으면 우선도를 되돌립니다(`NetPrioritizer::resolveSend`). */
        void                   resolveInFlightUpdates( Observer& observer ) const;
        const ServerNetObject& getNetObject( uint32 netObjectID ) const;
        /**
         * @brief 관찰자마다 스트리밍 소스(조종하는 복제 객체 위치 · 관찰자 반경 · 우선순위)를 채웁니다. 활성이고 복제 객체가 있는 관찰자만 연결 번호 순으로 담습니다.
         * @param outListSource 비우고 채웁니다.
         */
        FUNCTION( TestCallable )
        void collectStreamingSources( vector<StreamingSource>& outListSource ) const;

    private:
        unordered_map<uint32, ServerNetObject> _mapNetObject;
        unordered_set<uint32>                  _uniqueAlwaysRelevant; ///< `_bAlwaysRelevant` 인 복제 객체 id. `setNetObject` · `removeNetObject` 가 갱신하고, 관찰자마다 이것만 정책에 묻는다(월드 전체를 훑지 않는다)
        NetConnectionTable<Observer>           _observerTable;
        NetInterestGrid                        _interest;          ///< 복제 객체 위치(XZ 평면의 점)와 두 반경. 칸은 `initialize` 가 받은 월드 격자의 셀 크기, 키는 `NetInterestGrid::makeKey`
        vector<StreamingSource>                _listScratchSource; ///< `feedStreamingSources` 가 틱마다 다시 쓴다
        MMOReplicatorDesc                      _settings;
        IInterestPolicy                        _defaultPolicy;
        INetPeers*                             _pHost;
        const IInterestPolicy*                 _pPolicy;
        PROPERTY( NoSave )
        uint64 _sentUpdateCount;
        uint64 _oversizedNetObjectCount;
        PROPERTY( NoSave )
        uint64                              _outOfRangeNetObjectCount; ///< 자리가 선언 범위(`MMONetObjectPositionEntry`) 밖이라(NaN · 무한대 포함) 받지 않은 `setNetObject` 호출 수
        uint64                              _lastRevision;             ///< 마지막으로 준 상태 판. 64 비트라 감기지 않는다
        NetStateHistory                     _historyScratch;           ///< `setNetObject` 가 새 판의 기록을 만드는 자리(만든 뒤 맞바꿔 저장 공간을 다시 쓴다)
        BitWriter                           _rangeScratch;             ///< `setNetObject` 가 자리를 써 보는 자리(부를 때마다 다시 쓴다)
        NetParallelFor                      _parallel;
        NetParallelScratch<ObserverScratch> _observerScratch;   ///< 스레드마다 하나씩 둔다
        float32                             _tickDeltaTime;     ///< 이번 update 의 시간. 나눠 실행하는 본문이 읽는다
        float32                             _cellLoadingRadius; ///< `initialize` 가 받은 격자의 로딩 반경 — 새 관찰자의 소스 반경
        uint32                              _tick;              ///< `update` 마다 하나씩 올린다. 새로 보임과 갱신 메시지에 실어서 받는 쪽이 오래된 메시지를 버리게 한다
        Observer*                           _pRangeObserver;    ///< 나눠 실행하는 본문이 쓰는 `_observerTable` 칸 배열. 워커는 컨테이너를 직접 만지지 않는다
    };

    /**
     * @brief 클라이언트에서 일어난 일을 알리는 이벤트입니다.
     * @details 동적 복제 객체는 `Entered` · `Left`(게임이 스폰 · 지운다), 셀에 놓인 복제 객체는 `Bound` · `Unbound`(이미 있는 셀 오브젝트 `_staticObjectID` 에 묶고 푼다 — 지우지 않는다).
     *          종류가 달라 `Entered` 에만 스폰하는 게임은 셀 오브젝트를 두 번 만들 수 없다.
     *          `Entered` 로 세운 오브젝트는 존재를 복제가 정한다(`Left` 에 지운다) — 스트리밍 씬이 그 오브젝트를 런타임 스폰으로 셀에 넣어 셀과 함께 지우지 않게
     *          `GameObject::setAlwaysLoaded( true )` 로 세운다(서버 생성 번호 `NetObjectTableSubsystem::registerSpawnedWithID` 를 묶은 오브젝트는 이미 빠진다 — `SceneStreamingSubsystem::Grid::regroupObjects`).
     */
    struct MMOClientEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Entered = 0,
            Left,
            Updated,
            Bound,
            Unbound,
        };
        uint32 _netObjectID{ 0 };
        Type   _type{ Type::Entered };
        uint64 _staticObjectID{ 0 }; ///< `Bound` · `Unbound` · 정적 복제 객체의 `Updated` 일 때 묶인 셀 오브젝트의 런타임 id
    };

    /**
     * @class INetClientWorld
     * @brief 클라이언트 복제가 묻는 클라이언트 월드입니다 — 자리의 셀이 다 올랐는지, 셀에 놓인 복제 객체의 오브젝트가 있는지. 씬 구현은 `MMOSceneClientWorld` 입니다.
     */
    class INetClientWorld
    {
    public:
        INetClientWorld()          = default;
        virtual ~INetClientWorld() = default;

        INetClientWorld( const INetClientWorld& )            = delete;
        INetClientWorld& operator=( const INetClientWorld& ) = delete;

        /** @brief 자리 @p position 의 셀(바닥)이 다 올랐거나 기다릴 셀이 없으면 true 입니다. */
        virtual bool isPositionStreamed( const AbsolutePosition& position ) const = 0;
        /** @brief 파일 id @p staticID 인 셀 오브젝트가 드러나 있으면 그 런타임 id, 없으면 0 입니다. */
        virtual uint64 findStaticObject( uint64 staticID ) const = 0;
    };

    /**
     * @class MMOSceneClientWorld
     * @brief 씬 하나가 클라이언트 월드입니다 — 셀은 그 씬의 스트리밍(`SceneStreamingSubsystem::Grid::isCellStreamingCompleted`), 정적 복제 객체는 씬의 파일 id 표(`Scene::findObjectIDByFileID`).
     * @details 씬을 바꾸면 새 월드를 `MMOClientView::setWorld` 로 다시 건다.
     */
    class SW_KIT_API MMOSceneClientWorld final : public INetClientWorld
    {
    public:
        explicit MMOSceneClientWorld( const Scene& scene );

        bool   isPositionStreamed( const AbsolutePosition& position ) const override;
        uint64 findStaticObject( uint64 staticID ) const override;

    private:
        const Scene& _scene;
    };

    /**
     * @brief 클라이언트 복제 보기의 설정입니다. 범위 밖이면 `MMOClientView::setWorld` 가 거절합니다(`ConfigRangeUtil`).
     * @details 기본값이 없다(0 은 범위 밖) — 스트리밍하는 게임이 자기 Config 데이터에서 반드시 준다.
     */
    REFLECT()
    struct SW_KIT_API MMOClientViewDesc
    {
        REFLECT_BODY();
        PROPERTY( Min = 0.001, Units = s )
        Duration _cellHoldTimeout{}; ///< 셀이 오르기를 기다리며 복제 객체를 보류하는 최대 시간. 넘으면 경고하고 동적 복제 객체는 보이고 정적 복제 객체는 사라짐이 올 때까지 계속 보류한다
    };

    /**
     * @brief 클라이언트 쪽에서 보이는 복제 객체의 마지막 상태입니다.
     * @details 새로 보임의 타입 번호는 만들 때 받은 모음(@p acceptedTypes)에 든 것만 받는다. 없는 번호는 오류 로그와 함께 그 메시지를 깨진 것으로 버린다(언리얼이 모르는 NetGUID 묶음을 버리는 자리).
     */
    REFLECT( DevReflect )
    class SW_KIT_API MMOClientView : public NetTableHandler<MMOClientView, NetMMOMessage::Table, NetMessageDirection::ToClient>
    {
    public:
        REFLECT_BODY( DevReflect );

        explicit MMOClientView( const NetObjectTypeSet& acceptedTypes )
            : _acceptedTypes{ acceptedTypes }
        {
        }

        // 표의 메시지
        NetHandleResult receive( NetMessageKey<NetMMOEnterMessage>, const NetMessageContext& context, const MMOEnterBody& body );
        NetHandleResult receive( NetMessageKey<NetMMOLeaveMessage>, const NetMessageContext& context, const MMOLeaveBody& body );
        NetHandleResult receive( NetMessageKey<NetMMOUpdateMessage>, const NetMessageContext& context, const MMOUpdateBody& body );
        NetHandleResult receive( NetMessageKey<NetMMOLargeStateMessage>, const NetMessageContext& context, const MMOLargeStateBody& body );
        /** @brief 서버의 새 월드(새 연결 포함)에 들어왔습니다. 보이던 복제 객체와 보류한 복제 객체를 비우며, 새로 보임부터 다시 받습니다. */
        void onWorldOpened( uint32 generation ) override;
        void pollEvents( vector<MMOClientEvent>& outListEvent );

        /**
         * @brief 클라이언트 월드를 겁니다. 건 뒤로 새로 보인 복제 객체는 제 셀이 다 오르고(동적) 셀 오브젝트가 드러날 때까지(정적) 보류합니다(언리얼은 레벨 가시성으로 서버가 미루는 자리).
         * @details 월드가 없으면(스트리밍하지 않는 게임) 동적 복제 객체는 곧바로 보이고, 정적 복제 객체는 묶을 곳이 생기거나 사라짐이 올 때까지 보류한다(오류 로그).
         *          씬을 바꾸면 새 월드를 다시 건다 — @p world 는 다시 걸거나 `detachWorld` 할 때까지 살아 있어야 한다.
         * @return 설정이 범위 밖이면 오류를 남기고 false 이며 지난 월드를 둔다.
         */
        [[nodiscard]] bool setWorld( const INetClientWorld& world, const MMOClientViewDesc& settings );
        /** @brief 월드를 뗍니다. 보류한 동적 복제 객체는 기다릴 셀이 없어 곧바로 보이고, 정적 복제 객체는 계속 보류합니다. */
        void detachWorld();
        /**
         * @brief 보류한 복제 객체 가운데 셀이 오른 것을 놓습니다(복제 객체 id 순). 월드를 건 게임이 프레임마다 부릅니다.
         * @details 보류 시간(`MMOClientViewDesc::_cellHoldTimeout`)을 넘긴 동적 복제 객체는 경고한 뒤 보이고, 정적 복제 객체는 경고만 하고 사라짐이 올 때까지 보류한다(중복 스폰보다 안 보임).
         */
        void update( float32 deltaSeconds );

        /** @brief 보이는 복제 객체를 찾습니다. 보류 중이면 nullptr 입니다. */
        const MMONetObject* findNetObject( uint32 netObjectID ) const;
        /** @brief 보이는 복제 객체 수입니다(보류 제외). */
        int32 getNetObjectCount() const { return static_cast<int32>( _mapNetObject.size() ) - _heldCount; }

    private:
        /** @brief 클라이언트 복제 객체의 단계 — 한 id 는 둘 중 하나다(한 표에 들어 두 단계에 동시에 있을 수 없다). */
        ENUM()
        enum class ClientNetObjectState : uint8
        {
            Held,    ///< 셀 · 셀 오브젝트를 기다린다. 사건을 내지 않았다
            Visible, ///< `Entered` · `Bound` 를 냈다
        };

        struct ClientNetObject
        {
            MMONetObject         _netObject;
            uint64               _staticObjectID{ 0 }; ///< 묶인 셀 오브젝트(정적 복제 객체, `Visible` 일 때)
            uint32               _positionTick{ 0 };   ///< 마지막으로 적용한 자리의 서버 틱
            uint32               _stateTick{ 0 };      ///< 마지막으로 적용한 상태의 서버 틱. 큰 상태는 자리와 다른 메시지로 와서 따로 센다
            float32              _heldSeconds{ 0.0f }; ///< 보류한 시간(`Held` 일 때 쌓인다)
            ClientNetObjectState _state{ ClientNetObjectState::Held };
        };

        /**
         * @brief 틱 @p tick 의 자리를 적용하고 `Updated` 를 알립니다. @p pState 가 있으면 상태도 함께입니다.
         * @details 자리와 상태는 저마다 더 새 것을 이미 가졌으면 그대로 둔다 — 순서가 뒤바뀐 옛 갱신이 새 상태를 덮지 않는다. 모르는 복제 객체(새로 보임보다 먼저 왔거나 사라졌다)는 버린다.
         */
        void applyUpdate( uint32 tick, const MMONetObjectPositionEntry& placement, const vector<uint8>* pState );
        /** @brief 보이는 복제 객체가 바뀌었다고 알립니다. 보류 중이면 알리지 않습니다 — 놓을 때 마지막 상태로 알린다. */
        void notifyUpdated( const ClientNetObject& entry );

        /** @brief 복제 객체가 보일 수 있으면 true 이고 정적 복제 객체면 묶을 오브젝트를 @p outStaticObjectID 에 줍니다. 다른 복제 객체가 이미 묶은 오브젝트는 묶지 않습니다. */
        bool tryResolve( uint32 netObjectID, const MMONetObject& netObject, uint64& outStaticObjectID ) const;
        /** @brief 보류한 복제 객체를 보이게 하고 `Entered` · `Bound` 를 알립니다. */
        void makeVisible( uint32 netObjectID, ClientNetObject& entry, uint64 staticObjectID );
        /** @brief 보류한 복제 객체 id 를 오름차순으로 `_listScratchHeld` 에 모읍니다. */
        void collectHeldIDs();

    private:
        unordered_map<uint32, ClientNetObject> _mapNetObject{};    ///< 보류 · 보이는 복제 객체를 함께 든다(단계는 `ClientNetObject::_state`)
        unordered_map<uint64, uint32>          _mapBoundObject{};  ///< 묶인 셀 오브젝트 → 복제 객체 id. 한 오브젝트에 두 번째 묶기를 막는다
        vector<uint32>                         _listScratchHeld{}; ///< `update` 가 보류 id 를 순서대로 훑을 때 쓴다
        MMOClientViewDesc                      _settings{};
        const INetClientWorld*                 _pWorld{ nullptr };
        PROPERTY( NoSave )
        int32                              _heldCount{ 0 }; ///< `_mapNetObject` 가운데 `Held`(셀을 기다리며 보류 중인) 수
        NotificationBuffer<MMOClientEvent> _eventBuffer{};  ///< 갱신마다 객체당 하나씩 쌓이므로 꺼내지 않는 게임에도 상한이 있어야 한다
        PROPERTY( NoSave )
        SW_DEV_MEMBER( DevCounter )
        _staleUpdateCount;               ///< 순서가 뒤바뀌어 마지막으로 적용한 틱보다 오래돼서 버린 갱신 수
        NetObjectTypeSet _acceptedTypes; ///< 새로 보임이 받는 타입 번호(와이어 경계)
    };
} // namespace sw
