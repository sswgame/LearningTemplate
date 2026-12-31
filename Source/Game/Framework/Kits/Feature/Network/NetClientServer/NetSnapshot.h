/**
 * @file NetSnapshot.h
 * @brief 한 틱의 복제 객체 상태(복제 객체 id, 종류, 바이트)를 모은 스냅샷과 그 델타 직렬화입니다.
 * @details 서버와 클라이언트가 같은 코드로 쓰고 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/vector.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Network/Session/NetTableID.h"

#include "Game/Framework/Kits/Feature/Network/NetKitMessageRange.h"

#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Replication/NetInputReceiveBuffer.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 통째로 실은 복제 객체 하나입니다. */
    REFLECT()
    struct NetSnapshotObjectBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxNetObjectBytes = 255; ///< 복제 객체 하나의 상태 바이트 상한

        PROPERTY()
        uint32 _netObjectID{ 0 };
        PROPERTY()
        uint32 _typeID{ 0 }; ///< 받는 쪽은 `NetSnapshot::readDelta` 의 모음으로만 `NetObjectTypeID` 로 되돌린다
        PROPERTY( MaxCount = NetSnapshotObjectBody::kMaxNetObjectBytes, Min = 0, Max = 255 )
        vector<uint8> _state{};
    };

    /**
     * @brief 받는 클라이언트가 조종하는 복제 객체의 예측용 상태와, 그 상태를 만든 마지막 입력 틱입니다. 클라이언트 예측이 이 둘을 한 쌍으로 맞춥니다. 스냅샷 본문의 칸 그대로다.
     * @details 틱과 상태를 한 칸에 묶는다. 예전에는 틱만 스냅샷 머리에 싣고 상태는 복제 객체 목록에서 찾았는데,
     *          복제 객체는 예산 · 우선도 · 관련 정책으로 빠지거나 지난 기준 값으로 남을 수 있어 "새 틱 + 옛 상태" 를 비교하는 헛된 재조정이 났다.
     *          이 칸은 예산 순서 밖에서 스냅샷마다 싣는다. 언리얼의 자율 프록시 보정(ClientAdjustPosition)과 같은 자리이다.
     *          예측이 이 값에서 다시 돌므로 상태의 실수 칸은 `Step` 으로 깎지 않고, 크기는 확인된 기준에서 바뀐 조각만 실어 줄인다(`NetSnapshotBody::_ownerChangedChunk`).
     *          그리기만 하는 남의 상태(복제 객체)는 `Step` 으로 깎는다 — 소스 엔진이 자기 자리는 원본 실수로, 남의 자리는 낮은 정밀도로 보내는 나눔과 같다.
     */
    REFLECT()
    struct NetOwnerState
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = NetSnapshotObjectBody::kMaxNetObjectBytes, Min = 0, Max = 255 )
        vector<uint8> _buffer{};
        PROPERTY()
        uint32 _inputTick{ 0 }; ///< 서버가 이 상태를 만들 때 쓴 마지막 입력 틱
        PROPERTY()
        bool _bPresent{ false }; ///< 서버가 이 클라이언트의 상태를 아직 정하지 않았으면 false 이다
    };

    /** @brief 기준에서 바뀐 조각만 실은 복제 객체 하나입니다. 비트 수(조각 수)와 바이트 수는 받는 쪽 기준의 크기와 맞아야 한다. */
    REFLECT()
    struct NetSnapshotChunkBody
    {
        REFLECT_BODY();

        static constexpr int32 kDeltaChunkBytes = 4; ///< 칸 델타의 조각 크기
        static constexpr int32 kMaxChunkCount   = ( NetSnapshotObjectBody::kMaxNetObjectBytes + kDeltaChunkBytes - 1 ) / kDeltaChunkBytes;

        PROPERTY()
        uint32 _netObjectID{ 0 };
        PROPERTY( MaxCount = NetSnapshotChunkBody::kMaxChunkCount )
        DynamicBitset _changedChunk{}; ///< 조각마다 바뀌었는지
        PROPERTY( MaxCount = NetSnapshotObjectBody::kMaxNetObjectBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{}; ///< 바뀐 조각을 앞에서부터 이은 것
    };

    /** @brief 스냅샷(서버 → 클라이언트) 본문입니다. 채우고 읽는 규칙은 `NetSnapshot::writeDelta` · `readDelta` 다. */
    REFLECT()
    struct NetSnapshotBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxListedObjects = 512; ///< 목록 하나(사라짐 · 통째 · 조각)의 항목 상한. 메시지 하나(1024 B)에 드는 수보다 크게 잡아 바이트 예산이 먼저 막는다

        PROPERTY()
        uint32 _tick{ 0 };
        PROPERTY()
        bool _bHasBaseline{ false };
        /**
         * @brief 이 본문을 입힌 뒤의 목록이 받는 쪽이 가져야 할 복제 객체를 모두 담으면 true 입니다(`NetSnapshot::writeDelta` 가 정한다). 예산에 밀려 못 실은 것이 남았으면 false 다.
         * @details 기준 없는 본문이 false 면 받는 쪽은 가진 복제 객체를 지우지 않고 이어 둔다(`NetObjectState::_bCarried`) — 확인이 끊겨 기준을 잃은 연결에서 못 실린 복제 객체가 사라졌다
         *          다시 서지 않는다(언리얼은 채널이 닫혀야 액터가 사라진다). 이어 둔 것 가운데 서버가 더는 보내지 않는 것은 true 인 본문이 올 때 거둔다.
         */
        PROPERTY()
        bool _bComplete{ false };
        PROPERTY()
        uint32 _baselineTick{ 0 }; ///< 기준이 있을 때만 뜻이 있다
        PROPERTY()
        uint32 _firstMissingInputTick{ 0 };
        PROPERTY()
        NetOwnerState _ownerState{};
        /**
         * @brief 비었으면 `_ownerState._buffer` 가 상태 전체다. 아니면 조각마다 기준의 소유자 상태에서 바뀌었는지이고 `_ownerState._buffer` 는 바뀐 조각을 앞에서부터 이은 것이다.
         * @details 조각 수와 바이트 수는 받는 쪽 기준의 크기와 맞아야 하고, 기준 없는 본문에는 쓸 수 없다(`NetSnapshot::readDelta` 가 거절한다).
         */
        PROPERTY( MaxCount = NetSnapshotChunkBody::kMaxChunkCount )
        DynamicBitset _ownerChangedChunk{};
        PROPERTY( MaxCount = NetSnapshotBody::kMaxListedObjects )
        vector<uint32> _listRemoved{};
        PROPERTY( MaxCount = NetSnapshotBody::kMaxListedObjects )
        vector<NetSnapshotObjectBody> _listFull{};
        PROPERTY( MaxCount = NetSnapshotBody::kMaxListedObjects )
        vector<NetSnapshotChunkBody> _listChunk{};
    };

    /** @brief 입력 한 틱의 바이트입니다. */
    REFLECT()
    struct NetInputItemBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxInputBytes = 255; ///< 틱 하나의 입력 상한

        PROPERTY( MaxCount = NetInputItemBody::kMaxInputBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };

    /** @brief 입력 묶음(클라이언트 → 서버) 본문입니다 — 첫 틱과 그 뒤로 하나씩 이어지는 입력. */
    REFLECT( ReadValidate = validateRead )
    struct SW_KIT_API NetInputBody
    {
        REFLECT_BODY();

        static constexpr int32 kMaxInputCount = 32; ///< 입력 메시지 하나의 입력 수 상한

        PROPERTY()
        uint32 _firstTick{ 0 };
        PROPERTY( MaxCount = NetInputBody::kMaxInputCount )
        vector<NetInputItemBody> _listInput{};

        /** @brief @p window 의 확인되지 않은 입력을 오래된 것부터 메시지 상한 안에서 담습니다. 못 실은 새 입력은 확인이 올라간 뒤 다음 메시지가 싣는다. */
        static NetInputBody make( const NetInputSendWindow& window );
        /** @brief 마지막 틱이 틱의 범위를 넘으면 오류를 적습니다(틱이 감기면 옛 입력을 덮는다). */
        void validateRead( ValidationContext& context ) const;
    };

    /** @brief 스냅샷 확인(클라이언트 → 서버) 본문입니다 — 복원한 가장 새 틱. */
    REFLECT()
    struct NetSnapshotAckBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _tick{ 0 };
    };

    /**
     * @brief 클라이언트-서버 복제 키트의 메시지 표입니다. 종류 · 마스크 · 와이어 버전은 표에서 나온다(`NetMessageTable`).
     */
    struct NetClientServerMessage
    {
        using Table = NetWorldMessageTable<NetKitMessageRange::kClientServer,
                                           // 바뀐 복제 객체를 통째 또는 바뀐 조각(`NetSnapshot::kDeltaChunkBytes`)만 싣는다
                                           NetMessageBodyDesc<struct NetClientServerSnapshotMessage, 0, NetMessageDirection::ToClient, NetChannelType::UnreliableSequenced, NetSnapshotBody>,
                                           // 옛 확인은 새 확인이 덮는다
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct NetClientServerSnapshotAckMessage, 1, NetMessageDirection::ToServer, NetChannelType::UnreliableSequenced, NetSnapshotAckBody>, NetRequestLimit::kPerTick>,
                                           // 비신뢰 — 입력 창을 겹쳐 보내고 서버가 틱 번호로 거르므로 순서 보장이 필요 없다(언리얼 이동 RPC 와 같다).
                                           NetLimitedMessageDesc<NetMessageBodyDesc<struct NetClientServerInputMessage, 2, NetMessageDirection::ToServer, NetChannelType::Unreliable, NetInputBody>, NetRequestLimit::kPerTick>>;

        static constexpr int32 kMaxInputBytes      = NetInputItemBody::kMaxInputBytes; ///< 틱 하나의 입력 상한. 클라이언트는 넘는 입력을 보내지 않고, 서버는 넘는 길이를 손상된 메시지로 본다
        static constexpr int32 kMaxInputCount      = NetInputBody::kMaxInputCount;     ///< 입력 메시지 하나에 싣는 입력 수의 상한이자, 클라이언트가 확인을 기다리며 보관하는 입력 수의 상한이다. 두 쪽이 같은 값을 쓴다
        static constexpr int32 kMaxClaimsPerIntent = 8;                                ///< 의도 입력 하나(`ReplicationClient::sendIntent`)에 싣는 맞음 주장의 상한. 의도 + 주장이 `kMaxInputBytes` 안에 든다
        /**
         * @brief 입력 한 틱의 크기 규칙입니다(보내는 창과 받는 버퍼가 함께 쓴다).
         * @details 보던 시각은 의도 안에 있다(`ControlIntent::_viewTick` · 발동 사건마다) — 다시 보낸 옛 입력도 그 입력의 시각으로 랙 보정한다.
         */
        static constexpr NetInputFormat kInputFormat{ 0, kMaxInputBytes };
    };

    /**
     * @brief 복제 객체 하나의 상태입니다. 바이트의 뜻은 게임이 정하며, 위치와 체력 같은 값을 `BitWriter` 로 양자화해 넣습니다.
     * @details 기본 생성이 없다. 서버는 표에서 꺼낸 번호로, 클라이언트는 받는 모음(`NetObjectTypeSet::tryFromWire`)을 지난 번호로만 만든다(`NetObjectState{ {}, id, typeID }`).
     */
    struct NetObjectState
    {
        vector<uint8>   _buffer{};
        uint32          _netObjectID{ 0 };
        NetObjectTypeID _typeID; ///< 클라이언트가 어떤 오브젝트를 생성할지 정하는 프리팹 번호
        /**
         * @brief 상태 판 번호입니다. 서버(`ReplicationServer::endTick`)만 채우고 클라이언트 복원본은 0 입니다.
         * @details 종류나 바이트가 지난 틱과 다르면 서버 전체에서 하나씩 오르는 새 번호를 받는다 — 같은 판이면 같은 상태이고, 복제 객체를 지웠다 같은 id 로 다시 만들어도
         *          옛 판과 겹치지 않는다. "안 바뀜" 은 바이트 비교가 아니라 이 번호 비교다(언리얼 Iris 의 상태 바뀜 표시 · 소스 엔진의 복제 객체 변경 틱 자리).
         *          64 비트라 틱마다 복제 객체 수천이 바뀌어도 감기지 않는다.
         */
        uint64 _revision{ 0 };
        /** @brief 종류나 바이트 수가 마지막으로 바뀐 판입니다(서버만). 받는 쪽 판이 이보다 옛것이면 조각으로 이을 수 없어 통째로 싣는다. */
        uint64 _shapeRevision{ 0 };
        /**
         * @brief 바이트 조각(`NetSnapshot::kDeltaChunkBytes` 마다)이 마지막으로 바뀐 판입니다(서버만, 비었으면 통째로만 싣는다).
         * @details 받는 쪽 판이 b 면 그 뒤에 바뀐 조각(판 > b)만 실으면 된다 — 연결마다 기준 바이트를 두지 않고 칸 변경을 안다(언리얼 Push Model 의 바뀐 칸 표시,
         *          Iris 의 칸별 변경 마스크 자리). 게임이 준 바이트를 그대로 나누므로 손 상태 · 복제 스키마(`ReplicatedLayout`)가 같은 길을 탄다.
         */
        vector<uint64> _listChunkRevision{};
        /**
         * @brief 마지막으로 깨어난 서버 틱입니다 — 판이 오른 틱이거나 정책이 관련 여부가 바뀌었다고 알린 틱입니다. 서버만 채웁니다.
         * @details 이 틱에서 `ReplicationServerDesc::_dormancyTicks` 가 지나면 휴면이다(`ReplicationServer` 머리말). 판을 올리는 자리(`endTick`)가 함께 정하므로 깨우는 호출을 따로 두지 않는다.
         */
        uint32 _wakeTick{ 0 };
        /**
         * @brief 기준 없는 본문이 다 싣지 못해 지난 스냅샷에서 이어 둔 복제 객체면 true 입니다(받는 쪽만, `NetSnapshot::readDelta`). 값은 마지막으로 받은 상태 그대로다.
         * @details 서버가 통째로 다시 실으면 내리고, 끝까지 실리지 않은 것은 다 실었다는 본문(`NetSnapshotBody::_bComplete`)이 올 때 거둔다.
         */
        bool _bCarried{ false };
    };

    /**
     * @brief 서버가 연결 하나에 보낸 스냅샷의 기록입니다. 받는 쪽이 복원한 스냅샷과 같은 복제 객체를 같은 판으로 듭니다. 받는 쪽이 확인하면 다음 델타의 기준입니다.
     * @details 연결당 기록 메모리는 복제 객체 바이트 합이 아니라 복제 객체 수에 비례한다. 칸 델타도 기준의 바이트가 아니라 조각마다 바뀐 판(`NetObjectState::_listChunkRevision`)으로 고른다.
     *          소유자 상태만 바이트로 든다 — 연결마다 하나라 기록마다 `NetSnapshot::kMaxNetObjectBytes` 를 넘지 않는다.
     */
    struct SW_KIT_API NetSentSnapshot
    {
        /** @brief 연결에 보낸 복제 객체 하나의 기록입니다 — 바이트 없이 판만 듭니다(퀘이크 3 · 소스 엔진의 클라이언트 프레임이 복제 객체 번호만 들듯). */
        struct ObjectRecord
        {
            uint64 _revision{ 0 };
            uint32 _netObjectID{ 0 };
        };

        vector<ObjectRecord> _listNetObject{}; ///< 복제 객체 id 오름차순
        vector<uint8>        _ownerBuffer{};   ///< 이 스냅샷을 받은 쪽이 가진 소유자 상태(`NetOwnerState::_buffer` 전체)
        uint32               _tick{ 0 };

        const ObjectRecord* findNetObject( uint32 netObjectID ) const;
    };

    /** @brief 한 틱의 복제 객체 상태 모음입니다. 복제 객체 id 오름차순으로 보관하며, 델타가 두 스냅샷을 나란히 순회합니다. */
    REFLECT( DevReflect )
    struct SW_KIT_API NetSnapshot
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 서버가 연결 하나에 쓰는 델타의 재료입니다. 월드 목록을 연결마다 복사하지 않고 번호로 가리킵니다.
         * @details 예전에는 연결마다 관련 복제 객체의 상태 바이트를 스크래치 스냅샷에 복사했다.
         */
        struct DeltaSource
        {
            const vector<NetObjectState>& _listWorld;    ///< 이번 틱 월드(id 오름차순, `ReplicationServer::endTick`)
            const vector<uint32>&         _listRelevant; ///< 받는 쪽이 가져야 할 복제 객체의 `_listWorld` 번호(오름차순). 기준에 있고 여기 없으면 사라진 복제 객체로 싣는다
            const vector<int32>&          _listOrder;    ///< 이번에 실을 후보 — `_listRelevant` 의 인덱스이며 우선도가 높은 것이 먼저다. 없는 항목은 기준 값 그대로다
            const NetOwnerState&          _ownerState;   ///< 받는 클라이언트가 조종하는 복제 객체의 상태와 그 입력 틱
            uint32                        _tick{ 0 };
            uint32                        _firstMissingInputTick{ 0 };
        };

        /** @brief 복제 객체 하나의 상태 바이트 상한입니다. 넘는 복제 객체는 싣지 않으며, 복원한 스냅샷에도 넣지 않으므로 서버와 클라이언트의 기준이 같습니다. */
        static constexpr int32 kMaxNetObjectBytes = NetSnapshotObjectBody::kMaxNetObjectBytes;
        /** @brief 칸 델타의 조각 크기입니다. 조각마다 마스크 1 비트라 작을수록 덜 싣고 마스크가 는다 — 대개의 칸(실수 · 정수 하나)이 4 바이트다. */
        static constexpr size_t kDeltaChunkBytes = static_cast<size_t>( NetSnapshotChunkBody::kDeltaChunkBytes );
        /** @brief `writeDelta` 의 복제 객체별 결과입니다. `outListCurrent` 에 들어가는 값입니다. */
        static constexpr uint8 kNetObjectNotSent        = 0; ///< 예산에 들어가지 못했다. 받는 쪽은 기준 값을 그대로 쓴다
        static constexpr uint8 kNetObjectAlreadyCurrent = 1; ///< 받는 쪽 기준이 이미 지금 상태이다(확인된 것)
        static constexpr uint8 kNetObjectWritten        = 2; ///< 이번 메시지에 실었다. 받았는지는 확인을 봐야 안다

        vector<NetObjectState> _listNetObject{};
        uint32                 _tick{ 0 };
        uint32                 _firstMissingInputTick{ 0 }; ///< 서버가 받는 클라이언트의 입력을 빈틈없이 받았거나 이미 꺼낸 마지막 틱의 다음 틱이다. 클라이언트는 여기서부터 다시 보낸다
        NetOwnerState          _ownerState{};               ///< 받는 클라이언트가 조종하는 복제 객체의 상태와 그 입력 틱. 클라이언트 예측을 맞추는 데 쓴다

        const NetObjectState* findNetObject( uint32 netObjectID ) const;
        /** @brief 바이트 @p byteCount 의 조각 수입니다(마지막 조각은 짧을 수 있다). */
        static size_t computeChunkCount( size_t byteCount ) { return ( byteCount + kDeltaChunkBytes - 1 ) / kDeltaChunkBytes; }
        /**
         * @brief @p netObject 의 조각 판을 지난 틱의 같은 복제 객체 @p pPrevious(없으면 nullptr)에서 이어받고, 바이트가 바뀐 조각에 @p netObject 의 판을 적습니다(`ReplicationServer::endTick`).
         * @details 조각 판 목록은 @p pPrevious 에서 옮겨 온다 — 지난 틱 목록은 다음 틱의 빈 자리라 틱마다 할당하지 않는다.
         */
        static void updateChunkRevision( NetObjectState& inoutNetObject, NetObjectState* pPrevious );
        /**
         * @brief 서버가 @p pBaseline 대비 판이 바뀐 복제 객체, 사라진 복제 객체, 소유자 상태의 바뀐 조각을 본문에 담습니다. @p pBaseline 이 없으면 모두 담습니다.
         * @param maxBytes 메시지 전체의 상한입니다. 종류 · 세대 바이트, 머리, 사라진 목록을 포함하며 `NetConnection::kMaxSingleMessageSize` 로 잘립니다.
         *        넘치는 복제 객체와 사라진 복제 객체는 싣지 않고 @p outWritten 에 실은 것만 반영합니다.
         *        받는 쪽이 복원한 스냅샷은 기준에 실은 것을 더한 것이므로, 못 실은 것은 다음 델타가 다시 고릅니다.
         *        `kMaxNetObjectBytes` 를 넘는 복제 객체도 싣지 않습니다.
         * @param outBody 덮어씁니다.
         * @param outWritten 받는 쪽이 복원할 스냅샷의 기록(복제 객체 · 판)입니다. 항목을 덮어써 용량을 재사용하므로 서버는 보낸 링 버퍼의 슬롯을 넘깁니다.
         * @param outListCurrent `_listRelevant` 의 항목마다 `kNetObjectNotSent`, `kNetObjectAlreadyCurrent`, `kNetObjectWritten` 중 하나를 채웁니다.
         */
        static void writeDelta( const DeltaSource& source, const NetSentSnapshot* pBaseline, int32 maxBytes, NetSnapshotBody& outBody, NetSentSnapshot& outWritten,
                                vector<uint8>& outListCurrent );
        /** @brief `readDelta` 의 결과입니다. */
        ENUM()
        enum class ReadResult : uint8
        {
            Ok,
            BaselineMissing, ///< 형식은 맞지만 이을 기준(스냅샷 · 그 안의 복제 객체)이 없다. 서버가 곧 다른 기준으로 다시 보낸다
            Malformed,       ///< 기준의 크기와 맞지 않는 조각(복제 객체 · 소유자 상태) · 기준 없는 소유자 조각 · 두 번 실린 복제 객체 · 받는 모음에 없는 타입 번호. 깨진 메시지다(잘림 · 상한은 본문을 읽을 때 걸린다)
        };
        /**
         * @brief 받은 본문을 @p pBaseline 위에 복원합니다.
         * @details 타입 번호를 정수에서 `NetObjectTypeID` 로 바꾸는 자리는 여기 하나다(@p acceptedTypes 의 `tryFromWire`). 모르는 번호는 오류 로그를 남기고 `Malformed` 다.
         * @param pBaseline 본문의 기준 틱 스냅샷입니다. 기준 없는 본문이 다 싣지 못한 것이면(`_bComplete` 가 false) 받는 쪽의 가장 새 스냅샷을 넘겨 그 복제 객체를 이어 둡니다(없으면 nullptr — 빈 목록에서 시작한다).
         */
        [[nodiscard]] static ReadResult readDelta( const NetSnapshotBody& body, const NetSnapshot* pBaseline, const NetObjectTypeSet& acceptedTypes, NetSnapshot& outSnapshot );

    private:
        FUNCTION( TestCallable )
        void sortNetObjects();
    };
} // namespace sw
