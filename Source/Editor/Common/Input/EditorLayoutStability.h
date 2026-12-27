/**
 * @file EditorLayoutStability.h
 * @brief 에디터 창 배치가 자리 잡았는지의 판정입니다 — 기다림을 시작한 뒤에 연 프레임 둘이 연속으로 같은 배치면 자리 잡았다(`EditorAutomationInput::isLayoutStableAfter`).
 * @details 프레임을 열 때(`openFrame`) 입력이 다 들어갔으면 그 프레임에 지금 기다림 번호를 찍고, 그 프레임을 닫은 뒤(`closeFrame`) 배치 서명을 받는다. 서명은 닫은 자리에서 받는다 —
 *          다음 프레임을 열 때 받으면 닫은 프레임 끝의 판정(시나리오 실행기의 `onFrameEnd`)이 그 프레임을 보지 못해 정지 대기마다 호스트 프레임 하나를 더 썼다.
 *          ImGui 를 모른다(서명은 부르는 쪽이 낸다). 테스트가 프레임 차례를 직접 넣는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw::editor
{
    /**
     * @class EditorLayoutStability
     * @brief 기다림 번호와 프레임마다의 배치 서명 표본입니다(바로 앞 표본 하나만 든다).
     */
    class EditorLayoutStability
    {
    public:
        /** @brief 기다림을 시작합니다. 돌려준 번호는 다음에 여는 프레임부터 찍힌다 — 지금 열려 있는 프레임은 이 기다림 앞의 화면이다. */
        [[nodiscard]] uint32 beginWait() { return ++_waitSerial; }
        /** @brief 마지막 `beginWait` 의 번호입니다. */
        [[nodiscard]] uint32 getWaitSerial() const { return _waitSerial; }
        /**
         * @brief 프레임을 엽니다. @p bInputDelivered 는 앞 단계가 넣은 입력이 이 프레임까지 다 들어갔는지입니다.
         * @details 다 들어간 프레임만 지금까지 시작한 기다림 모두의 뒤에 그리는 화면이다. 입력이 남은 프레임(끌기 · 더블클릭의 중간)에는 번호를 찍지 않는다 —
         *          찍으면 마지막 뗌이 들어간 프레임이 그 앞 프레임과 짝이 되어, 뗌의 결과가 다음 프레임에 그려지기 전에 기다림이 놓였다.
         */
        void openFrame( bool bInputDelivered ) { _openFrameTag = bInputDelivered ? _waitSerial : 0; }
        /**
         * @brief 연 프레임을 닫은 뒤 부릅니다. @p frame 은 그 프레임의 번호, @p signature 는 닫은 뒤의 배치 서명입니다.
         * @return 서명이 앞 표본과 다르면 true 입니다(부르는 쪽이 바뀐 까닭을 적는다). 사이에 빠진 프레임이 있으면 서명이 같아도 이어진 것으로 치지 않는다
         */
        [[nodiscard]] bool closeFrame( uint32 frame, uint64 signature )
        {
            const bool bChanged = _signature != signature;
            const bool bStayed  = _frame + 1 >= frame && bChanged == false;
            // 짝의 번호는 둘 중 작은 쪽이다 — 입력이 남은 프레임(0)이 낀 짝은 어느 기다림에도 서지 않는다.
            _stablePairTag = bStayed ? ( _tag < _openFrameTag ? _tag : _openFrameTag ) : 0;
            _signature     = signature;
            _frame         = frame;
            _tag           = _openFrameTag;
            return bChanged;
        }
        /** @brief @p waitSerial 이상이 찍힌 프레임 둘이 연속으로 같은 서명이면 true 입니다. 0(기다림을 시작하지 못했다)은 늘 false 다. */
        [[nodiscard]] bool isStableAfter( uint32 waitSerial ) const
        {
            return waitSerial != 0 && _stablePairTag >= waitSerial;
        }

    private:
        uint64 _signature{ 0 };     ///< 마지막으로 닫은 프레임의 배치 서명
        uint32 _frame{ 0 };         ///< `_signature` 의 프레임 번호
        uint32 _tag{ 0 };           ///< `_signature` 의 프레임이 열릴 때 찍힌 기다림 번호(입력이 남은 프레임은 0)
        uint32 _stablePairTag{ 0 }; ///< 마지막 표본이 바로 앞 표본과 같으면 두 표본의 번호 중 작은 쪽, 다르면 0
        uint32 _waitSerial{ 0 };    ///< 마지막 `beginWait` 의 번호
        uint32 _openFrameTag{ 0 };  ///< 지금 열린(또는 마지막으로 연) 프레임에 찍은 기다림 번호(입력이 남은 프레임은 0)
    };
} // namespace sw::editor
