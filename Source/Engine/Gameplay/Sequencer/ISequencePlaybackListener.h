/**
 * @file ISequencePlaybackListener.h
 * @brief 컷씬 재생기(`SequencePlayerComponent`)의 재생 기록을 받는 개발 구현의 인터페이스입니다.
 * @details 거는 대상은 `DevCallTable::_sequencePlayback` 이고 구현은 `Dev/Tools/Diagnostics/Interface/SequencePlaybackHistory.cpp` 다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

namespace sw
{
    enum class SequenceHistoryType : uint8;

    class SequencePlayerComponent;

    /**
     * @class ISequencePlaybackListener
     * @brief 플레이어마다 시작 · 끝 · 이벤트 · 카메라 신호 · 묶이지 않은 바인딩을 받습니다.
     */
    class ISequencePlaybackListener
    {
    public:
        virtual ~ISequencePlaybackListener() = default;

        /**
         * @brief @p player 의 재생에 @p type 의 일이 있었습니다.
         * @param bindingID 관계된 바인딩 id 입니다(없으면 `kSequenceNoBinding`).
         * @param detail 종류별 덧값입니다(카메라 신호의 `SequenceCameraSignalType`, 나머지는 0).
         */
        virtual void onPlaybackRecorded( const SequencePlayerComponent& player, SequenceHistoryType type, int32 frame, uint32 bindingID, string_view name, uint8 detail ) = 0;
        /** @brief 카메라 신호를 모을지 정합니다. @p inoutbCollect 는 듣는 쪽이 있으면 true 로 옵니다. 듣는 쪽 없이도 기록하려면 true 로 바꿉니다. */
        virtual void onCameraSignalsCollecting( bool& inoutbCollect ) = 0;
        /** @brief @p player 가 사라집니다. 버린 로드의 씬은 워커에서 사라질 수 있습니다. */
        virtual void onPlayerDestroyed( const SequencePlayerComponent& player ) = 0;
    };
} // namespace sw
