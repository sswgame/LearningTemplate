/**
 * @file NetStateDelta.h
 * @brief 복제 객체의 상태 바이트에서 바뀐 몫만 싣는 델타와, 그것을 고르는 판 기록입니다. 복제 키트(`NetClientServer` · `NetMMO`)가 함께 씁니다.
 * @details 바이트의 뜻을 몰라도 되므로 손 상태와 복제 스키마가 같은 길을 탄다. 보내는 쪽은 상태마다 판 기록(`NetStateHistory`) 하나를 두고 연결마다는 받는 쪽이 가진 판 번호만 든다 —
 *          연결마다 기준 바이트를 두지 않는다(언리얼 Push Model 의 바뀐 칸 표시, Iris 의 칸별 변경 마스크 자리).
 * @code
 *     if ( object._state != newState ) { scratch.advance( object._history, object._state, newState, ++lastRevision ); std::swap( object._history, scratch ); }
 *     if ( object._history.tryFillDelta( object._state, receiverRevision, body._delta ) == false ) ...   // 통째로 싣는다
 *     if ( body._delta.tryApply( state ) == false ) return NetHandleResult::Malformed;                   // 받는 쪽
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/DynamicBitset.h"
#include "Core/Container/vector.h"

#include "Engine/System/Config/Network/NetLimitSettings.h"

#include "Foundation/Network/Connection/NetConnection.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 상태 바이트의 길이가 바뀐 자리 하나입니다 — 목록에 원소를 더하거나 빼면 그 원소의 바이트만큼 뒤가 밀린다.
     * @details 이것이 없으면 길이가 바뀔 때마다 뒤쪽 바이트가 모두 달라 상태를 통째로 다시 싣는다. 언리얼의 배열 델타는 원소를 번호로 견줘 가운데에 끼우면 뒤쪽 원소를 모두 다시 싣는데,
     *          여기는 밀린 뒤쪽이 그대로라 바뀐 원소 몫만 간다.
     *          밀린 양이 바이트의 배수가 아니면(8 비트보다 작은 원소의 목록) 뒤쪽이 더 실릴 뿐 결과는 같다.
     */
    REFLECT()
    struct NetStateSplice
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _offset{ 0 };
        PROPERTY()
        int32 _sizeChange{ 0 }; ///< 양수면 `_offset` 에 그만큼 0 을 끼우고(값은 바뀐 조각으로 온다), 음수면 그 자리에서 그만큼 지운다
    };

    /**
     * @brief 기준 상태에서 바뀐 조각입니다. 길이 변화를 먼저 입힌 뒤 바뀐 조각을 덮습니다.
     * @details 조각 마스크는 두 층이다: 묶음(조각 8 개)마다 바뀌었는지 한 비트, 바뀐 묶음에만 그 안의 조각 마스크 한 바이트. 조각마다 한 비트면 상태가 커질수록 바뀐 것 없는 쪽의
     *          마스크가 메시지를 채운다. 묶음 수와 바이트 수는 받는 쪽 기준에 길이 변화를 입힌 크기와 맞아야 한다.
     */
    REFLECT()
    struct SW_API NetStateDelta
    {
        REFLECT_BODY();

        /**
         * @brief 와이어가 나를 수 있는 상태 하나의 바이트 수입니다 — 개수 칸(`MaxCount`)의 폭이라 컴파일 때 정해진다. 실제 상한은 설정이 정하는 `getMaxStateBytes` 이고 이것을 넘지 못한다.
         * @details 메시지 하나에 들지 않는 상태는 신뢰 채널이 조각으로 나르므로 상태의 모양이 아니라 신뢰 메시지의 상한에서 나온다.
         */
        static constexpr int32 kMaxWireStateBytes = NetLimitSettings::kMaxObjectStateLimit;
        static_assert( kMaxWireStateBytes < NetConnection::kMaxReliableMessageSize, "one state must fit one reliable message with its header" );
        static_assert( NetLimitSettings::kMinObjectStateLimit >= NetConnection::kMaxSingleMessageSize, "a state inside one unreliable message must never exceed the configured limit" );
        /**
         * @brief 비신뢰 메시지에 바로 싣는 상태(통째 · 묶음 마스크를 더한 바뀐 조각)의 상한입니다. 이런 상태 둘이 함께 메시지 하나(1024 B)에 든다 — 머리 · 자리 바꿈의 몫으로 192 를 뺐다.
         * @details 첫 항목은 틱 예산을 넘어도 메시지 상한까지 실리므로(`NetSendBudget`) 이 크기 안의 항목은 예산이 작은 연결에서도 밀리기만 하고 빠지지 않는다.
         */
        static constexpr int32 kMaxInlineBytes = ( NetConnection::kMaxSingleMessageSize - 192 ) / 2;
        static constexpr int32 kChunkBytes     = 4; ///< 조각 크기. 작을수록 덜 싣고 마스크가 는다 — 대개의 칸(실수 · 정수 하나)이 4 바이트다
        static constexpr int32 kChunksPerGroup = 8; ///< 묶음 하나의 조각 수 — 조각 마스크가 한 바이트다
        static constexpr int32 kGroupBytes     = kChunkBytes * kChunksPerGroup;
        static constexpr int32 kMaxGroupCount  = ( kMaxWireStateBytes + kGroupBytes - 1 ) / kGroupBytes;
        static constexpr int32 kMaxSpliceCount = 7; ///< 기준 뒤로 이어 붙이는 길이 변화의 상한(개수 칸 3 비트). 더 바뀌었으면 통째로 싣는다

        PROPERTY( MaxCount = NetStateDelta::kMaxSpliceCount )
        vector<NetStateSplice> _listSplice{}; ///< 기준 뒤의 길이 변화. 앞에서부터 차례로 입힌다
        PROPERTY( MaxCount = NetStateDelta::kMaxGroupCount )
        DynamicBitset _changedGroup{}; ///< 묶음마다 바뀐 조각이 있는지
        PROPERTY( MaxCount = NetStateDelta::kMaxInlineBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{}; ///< 바뀐 묶음마다 조각 마스크 한 바이트와 바뀐 조각을 앞에서부터 이은 것

        /**
         * @brief 상태 하나의 바이트 상한입니다(`NetLimitSettings::_maxObjectStateBytes`). 보내는 쪽은 넘는 상태를 오류로 알리고 받는 쪽은 깨진 메시지로 본다.
         * @details 값은 서버 설정이 정하고 접속한 클라이언트는 서버의 값을 받는다(`NetSessionSubsystem::getLimits`).
         */
        static int32 getMaxStateBytes();
        /** @brief 조각으로 나눠 보내는 상태 전체(`NetStatePiece`)의 바이트 상한입니다(`NetLimitSettings::_maxSplitStateBytes`). 받는 쪽은 넘는 크기를 깨진 메시지로 본다. */
        static int32 getMaxSplitStateBytes();
        /** @brief 상태 @p byteCount 바이트가 `getMaxStateBytes` 를 넘으면 true 입니다. */
        static bool isOverStateLimit( size_t byteCount ) { return byteCount > static_cast<size_t>( getMaxStateBytes() ); }
        /**
         * @brief 받는 쪽 — 기준 바이트 @p inoutState 를 이 델타만큼 고칩니다. 자리 · 묶음 수 · 마스크 · 바이트 수가 기준과 맞지 않으면 false 이고 @p inoutState 는 쓸 수 없는 값입니다(받은 수를 믿지 않는다).
         * @details 상태는 `getMaxStateBytes` 를 넘지 못하고 받은 조각 바이트보다 더 자라지도 못한다 — 몇 바이트짜리 메시지로 받는 쪽 메모리를 불리지 못한다.
         */
        [[nodiscard]] bool tryApply( vector<uint8>& inoutState ) const;
        /**
         * @brief 길이가 같은 두 상태에서 바뀐 조각만 `_changedGroup` · `_bytes` 와 같은 꼴로 담습니다. 받는 쪽이 하나뿐이라 판 기록을 두지 않는 상태(소유자 상태)가 쓴다.
         * @return 길이가 다르거나 통째보다 작아지지 않으면 false 입니다.
         */
        [[nodiscard]] static bool tryCompareChunks( const vector<uint8>& baseline, const vector<uint8>& state, DynamicBitset& outChangedGroup, vector<uint8>& outBytes );
        /** @brief `tryCompareChunks` 로 담은 조각을 기준 바이트 @p inoutState 위에 덮습니다. 기준의 크기와 맞지 않으면 false 입니다. */
        [[nodiscard]] static bool tryApplyChunks( const DynamicBitset& changedGroup, const vector<uint8>& bytes, vector<uint8>& inoutState );
    };

    /** @brief 바뀐 조각만 실은 복제 객체 하나입니다. */
    REFLECT()
    struct NetObjectStateDelta
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _netObjectID{ 0 };
        PROPERTY()
        NetStateDelta _delta{};
    };

    /**
     * @brief 상태 하나가 어느 판에서 어디가 바뀌었는지의 기록입니다(보내는 쪽만). 받는 쪽이 판 b 를 가졌으면 그 뒤에 바뀐 조각(판 > b)만 실으면 됩니다.
     * @details 판 번호는 쓰는 쪽이 준다 — 하나씩 올라 같은 번호를 다시 쓰지 않아야 한다.
     */
    struct SW_API NetStateHistory
    {
        /** @brief 길이가 바뀐 기록 하나입니다 — 판 `_revision` 의 상태가 바로 앞 판에서 `_splice` 만큼 밀렸다. */
        struct SpliceRecord
        {
            uint64         _revision{ 0 };
            NetStateSplice _splice{};
        };

        vector<uint64>       _listChunkRevision{}; ///< 조각마다 마지막으로 바뀐 판. 비었으면 통째로만 싣는다
        vector<SpliceRecord> _listSplice{};        ///< `_shapeRevision` 뒤에 길이가 바뀐 기록(오래된 것부터 `NetStateDelta::kMaxSpliceCount` 개까지)
        uint64               _shapeRevision{ 0 };  ///< 조각으로 이을 수 있는 가장 옛 판 — 새로 시작한 판이거나 `_listSplice` 에서 밀려난 길이 변화의 판이다. 받는 쪽 판이 이보다 옛것이면 통째다

        /** @brief 지난 판과 이어지지 않는 상태(@p byteCount 바이트)로 새로 시작합니다. */
        void reset( size_t byteCount, uint64 revision );
        /**
         * @brief 바이트가 @p oldState 에서 @p newState 로 바뀐 새 판 @p revision 의 기록입니다. 지난 기록 @p inoutPrevious(이것과 다른 것)의 저장 공간을 가져와 씁니다.
         * @details 길이가 바뀌었으면 어디서 밀렸는지 찾아 적고, 밀린 뒤쪽은 값이 같은 한 옛 판을 그대로 둔다.
         */
        void advance( NetStateHistory& inoutPrevious, const vector<uint8>& oldState, const vector<uint8>& newState, uint64 revision );
        /**
         * @brief 받는 쪽 판이 @p baselineRevision 일 때 그 뒤의 길이 변화와 바뀐 조각만 @p outDelta 에 담습니다. @p state 는 이 기록의 지금 상태입니다.
         * @return 조각으로 이을 수 없거나(길이 변화의 기록이 밀려났다 · 조각 판이 없다) 통째보다 작아지지 않거나 묶음 마스크까지 더해 `NetStateDelta::kMaxInlineBytes` 를 넘으면 false 입니다.
         */
        [[nodiscard]] bool tryFillDelta( const vector<uint8>& state, uint64 baselineRevision, NetStateDelta& outDelta ) const;
    };
} // namespace sw
