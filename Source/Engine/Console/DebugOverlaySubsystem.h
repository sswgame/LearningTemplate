/**
 * @file DebugOverlaySubsystem.h
 * @brief 모듈 사이에서 쓰는 디버그 오버레이입니다(게임이 키를 쓰고 에디터가 읽습니다).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /** @brief 오버레이에 그릴 한 줄입니다(키 · 글로 바꾼 값). */
    struct DebugOverlayRow
    {
        string _key;
        string _value;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 장르에 묶이지 않는 디버그 오버레이 상태입니다.
     * @details float32 게이지 · 짧은 문자열을 hashed_string 키로 기록합니다.
     */
    struct SW_API DebugOverlaySubsystem : public Subsystem
    {
        /** @brief 서브시스템 이름입니다. 초기화 · 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)만 컬렉션이 정한다. */
        static constexpr const utf8*              kSubsystemName   = "DebugOverlay";
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 디버그 화면

        unordered_map<hashed_string, float32> _mapFloat;
        unordered_map<hashed_string, string>  _mapString;
        uint8                                 _bVisible : 1;
        [[maybe_unused]] uint8                _reserved : 7;

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }
        void                resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*         findGameInstanceState() const override;

        DebugOverlaySubsystem()
            : _mapFloat{}
            , _mapString{}
            , _bVisible{ SW_TRUE }
            , _reserved{ 0 } {}

        /** @brief float32 값을 넣습니다. */
        void setFloat( hashed_string key, float32 value );
        /** @brief float32 값을 읽습니다. */
        float32 getFloat( hashed_string key, float32 defaultValue = 0.0f ) const;
        /** @brief 문자열 값을 넣습니다. */
        void setString( hashed_string key, string_view value );
        /** @brief 문자열 값을 읽습니다. */
        string getString( hashed_string key ) const;
        /** @brief 키 하나를 지웁니다(float · 문자열 모두). */
        void remove( hashed_string key );
        /** @brief 비웁니다. */
        void clear();
        /**
         * @brief 그릴 줄을 키 사전순으로 채웁니다. float 은 소수 둘째 자리까지, 빈 문자열 값은 뺍니다.
         * @details 에디터 게임 뷰가 이 줄을 게임 화면 왼쪽 아래에 그립니다. 판정이 여기 있어 ImGui 없이 테스트합니다.
         */
        void collectRows( vector<DebugOverlayRow>& outListRow ) const;

        SW_SUBSYSTEM_SLOT( DebugOverlaySubsystem, Required );
    };
} // namespace sw
