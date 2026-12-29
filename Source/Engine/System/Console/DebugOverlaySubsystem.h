/**
 * @file DebugOverlaySubsystem.h
 * @brief 모듈 사이에서 쓰는 디버그 오버레이입니다(게임이 키를 쓰고 에디터가 읽습니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /**
     * @brief 장르에 묶이지 않는 디버그 오버레이 상태입니다.
     * @details float32 게이지 · 짧은 문자열을 hashed_string 키로 기록합니다.
     */
    struct SW_API DebugOverlaySubsystem : public Subsystem
    {
        /** @brief 오버레이에 그릴 한 줄입니다(키 · 글로 바꾼 값). */
        struct Row
        {
            string _key;
            string _value;
        };

        /** @brief 서브시스템 이름입니다. 초기화 · 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)만 컬렉션이 정한다. */
        SW_SUBSYSTEM_NAME( "DebugOverlay", MemoryTag::EngineMisc );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 디버그 화면

        unordered_map<hashed_string, float32> _mapFloat;
        unordered_map<hashed_string, string>  _mapString;
        uint8                                 _bVisible : 1;
        [[maybe_unused]] uint8                _reserved : 7;

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        DebugOverlaySubsystem()
            : _mapFloat{}
            , _mapString{}
            , _bVisible{ SW_TRUE }
            , _reserved{ 0 } {}

        /** @brief float32 값을 넣습니다. */
        void setFloat( const hashed_string& key, float32 value );
        /**
         * @brief 그릴 줄을 키 사전순으로 채웁니다. float 은 소수 둘째 자리까지, 빈 문자열 값은 뺍니다.
         * @details 에디터 게임 뷰가 이 줄을 게임 화면 왼쪽 아래에 그립니다. 판정이 여기 있어 ImGui 없이 테스트합니다.
         */
        void collectRows( vector<Row>& outListRow ) const;

        SW_SUBSYSTEM_SLOT( DebugOverlaySubsystem, Required, GameVisible );

    private:
        friend struct DebugOverlaySubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 비웁니다. */
        void clear();
    };
} // namespace sw
