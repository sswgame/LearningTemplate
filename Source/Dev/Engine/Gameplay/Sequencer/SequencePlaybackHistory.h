/**
 * @file SequencePlaybackHistory.h
 * @brief 컷씬 재생기의 최근 재생 기록입니다. 에디터 컷씬 디버거 · 감시 값 `Sequence.History` · 네트워크 재생 하네스가 읽습니다.
 * @details 적는 것은 `EngineDevTable::_sequencePlayback` 에 건 구현이다(.cpp). 플레이어마다 고정 용량(`kCapacity`)의 고리 버퍼라 오래 돌아도 늘지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Gameplay/Sequencer/SequenceDiagnosticRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SequencePlayerComponent;

    /**
     * @class SequencePlaybackHistory
     * @brief 최근 기록 `kCapacity` 줄의 고리 버퍼입니다. 넘치면 가장 오래된 줄을 덮는다.
     */
    REFLECT( DevReflect )
    class SW_DEV_ENGINE_API SequencePlaybackHistory
    {
    public:
        /** @brief 기록 한 줄입니다. 이름은 고정 길이로 잘라 담는다(할당 없음). */
        struct HistoryEntry
        {
            uint32                                 _binding{ 0 }; ///< 관계된 바인딩 id(없으면 0)
            int32                                  _frame{ 0 };   ///< 시퀀스 프레임
            fixed_string<constant::buffer::kMax64> _name{};       ///< 항목 이름(또는 바인딩 이름)
            SequenceHistoryType                    _type{ SequenceHistoryType::Started };
            uint8                                  _detail{ 0 }; ///< 종류별 덧값(카메라 신호의 종류)
        };

        REFLECT_BODY( DevReflect );
        /** @brief 담는 줄 수입니다. 디버거 화면 한 장과 시나리오 판정에 넉넉한 길이다. */
        static constexpr uint32 kCapacity = 32;

        SequencePlaybackHistory();

        /** @brief @p player 의 지금까지의 기록을 복사해 돌려줍니다. 재생한 적이 없으면 빈 기록입니다. */
        [[nodiscard]] static SequencePlaybackHistory makeCopyOf( const SequencePlayerComponent& player );

        /** @brief 줄을 더합니다. */
        void record( SequenceHistoryType type, int32 frame, uint32 bindingID, string_view name, uint8 detail = 0 );
        /** @brief 지금 담긴 줄 수입니다(최대 `kCapacity`). */
        uint32 getCount() const { return _listEntry.size(); }
        /** @brief 담긴 줄 @p index 입니다(0 이 가장 오래된 줄). 범위 밖이면 멈춘다(부르는 쪽이 `getCount` 로 돈다). */
        const HistoryEntry& getEntry( uint32 index ) const;
        /** @brief 담긴 줄 가운데 종류가 @p type 인 줄 수입니다(감시 값 · 테스트). */
        uint32 countOfType( SequenceHistoryType type ) const;

    private:
        PROPERTY( NoSave )
        RingBuffer<HistoryEntry, kCapacity> _listEntry;
        PROPERTY( NoSave )
        uint64 _recordedCount;
    };
} // namespace sw
