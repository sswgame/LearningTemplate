/**
 * @file IStateChangeListener.h
 * @brief 실행 중 상태 변경(머티리얼 값 · 블랙보드 값 · 동작 호출)을 받는 창구(`IStateChangeListener`)와, 세터가 앞 · 뒤 값을 견줘 알리는 범위(`ScopedStateChange`)입니다.
 * @details 기록은 개발 도구 `Dev/Tools/Diagnostics/StateChangeHistorySubsystem` 하나가 들고 이 칸에 건다. 받는 쪽이 꺼져 있으면 값을 글로 바꾸지 않고, 배포 구성은 Dev 모듈이 없어 칸이 늘 비고 범위는 그 칸만 본다.
 *          새로 추적할 상태는 `StateChangeType` 에 한 줄을 더하고 그 세터에 범위 하나를 둔다. 켜고 끄기 · 상한 · 명령 · HUD 는 열거를 따른다.
 *          `MaterialChangeLog` 는 "누가 바뀌었나" 만 렌더 수집에 알리는 엔진 기능이고, 여기는 "무엇이 무엇으로 바뀌었나" 를 사람이 볼 때만 적는다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 상태 변경의 종류입니다. 종류마다 따로 켠다. 머티리얼 종류는 `Material` 까지다(`StateChange::isMaterialType`). */
    ENUM()
    enum class StateChangeType : uint8
    {
        Parameter = 0, ///< 머티리얼 · 파라미터 묶음의 값(스칼라 · 벡터 · 색 · 글)
        Texture,       ///< 텍스처 경로
        Permutation,   ///< 정적 스위치 · 키워드 — 셰이더 변형(PSO)이 바뀐다
        Material,      ///< 메시가 쓰는 머티리얼 · 머티리얼 인스턴스
        Blackboard,    ///< AI 블랙보드 키의 값
        Action,        ///< 게임 동작 호출. 앞 값은 시작 · 중단 표시, 새 값은 결과다
        Count,
    };

    /** @brief 변경 하나입니다. 글은 `recordStateChange` 가 도는 동안만 살아 있다. */
    struct StateChange
    {
        StateChangeType _type{ StateChangeType::Parameter };
        const void*     _pOwner{ nullptr }; ///< 바뀐 객체의 주소(같은 이름의 인스턴스를 가르는 데만 쓴다 — 따라가지 않는다)
        string_view     _ownerName;         ///< 머티리얼 이름(인스턴스는 부모 이름) · 묶음의 경로 · 메시와 블랙보드는 오브젝트 이름. 이름을 모르면 비었다
        hashed_string   _name;              ///< 파라미터 · 스위치 · 블랙보드 키 · 동작 이름(머티리얼 교체는 비었다)
        string_view     _previous;          ///< 비었으면 값이 없었다(머티리얼 교체는 처음 지정한 것)
        string_view     _current;

        /** @brief 머티리얼을 바꾼 종류이면 true 입니다(에디터 렌더 디버거가 보이는 것). */
        static constexpr bool isMaterialType( StateChangeType type ) { return type <= StateChangeType::Material; }
    };

    /**
     * @class IStateChangeListener
     * @brief 상태 변경을 받는 창구입니다. 바꾼 스레드(게임 스레드 · 씬 로드 워커)에서 세터 안에서 불린다 — 받는 쪽이 호출 스택으로 누가 바꿨는지 안다.
     */
    class SW_API IStateChangeListener
    {
    public:
        virtual ~IStateChangeListener() = default;
        /** @brief 종류 @p type 의 기록을 받는지입니다(어느 스레드에서든 부른다). */
        [[nodiscard]] virtual bool isRecording( StateChangeType type ) const      = 0;
        virtual void               recordStateChange( const StateChange& change ) = 0;

        /** @brief 지금 종류 @p type 을 기록하는 창구입니다. 없거나 꺼져 있으면 nullptr 입니다. */
        [[nodiscard]] static IStateChangeListener* findRecording( StateChangeType type );

        SW_SUBSYSTEM_SLOT_WITH( IStateChangeListener, IStateChangeListener, build::PresentInDev<SubsystemSlot>, Optional, HostOnly );
    };

    /**
     * @class ScopedStateChange
     * @brief 세터 하나의 범위입니다. 열 때와 닫힐 때 @p TDescribe 로 값을 글로 떠, 달라졌으면 창구에 알립니다. 세터가 거절 · 같은 값으로 일찍 돌아가면 알리지 않는다.
     */
    template <typename TDescribe>
    class ScopedStateChange
    {
    public:
        ScopedStateChange( StateChangeType type, const void* pOwner, string_view ownerName, const hashed_string& name, TDescribe describe )
            : _pListener{ IStateChangeListener::findRecording( type ) }
            , _describe{ describe }
            , _change{ type, pOwner, ownerName, name, {}, {} }
            , _previous{}
        {
            if ( _pListener != nullptr )
                _previous = _describe();
        }

        ~ScopedStateChange()
        {
            if ( _pListener == nullptr )
                return;
            const string current = _describe();
            if ( current == _previous )
                return;
            _change._previous = _previous;
            _change._current  = current;
            _pListener->recordStateChange( _change );
        }

        ScopedStateChange( const ScopedStateChange& )            = delete;
        ScopedStateChange& operator=( const ScopedStateChange& ) = delete;

    private:
        IStateChangeListener* _pListener;
        TDescribe             _describe;
        StateChange           _change;
        string                _previous;
    };
} // namespace sw
