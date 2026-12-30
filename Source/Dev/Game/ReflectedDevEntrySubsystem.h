/**
 * @file ReflectedDevEntrySubsystem.h
 * @brief 반사 함수의 `FUNCTION( DevCommand = "…" )` · `FUNCTION( Watch = "…" )` 와 반사 필드의 `PROPERTY( Watch = "…" )` 를 개발 명령 · 자동화 감시 값으로 올리는 색인입니다(언리얼 `UFUNCTION(Exec)` 자리).
 * @details 런타임 형식은 메타데이터 한 줄만 적고 Dev 는 그 형식의 헤더를 include 하지 않는다. 형식 이름과 메서드 · 필드 이름으로 찾는다. 필드 감시 값은 getter 없이 private 필드를 읽는다.
 *          개발 도구만 부르는 함수는 런타임 형식이 아니라 Dev 쪽 짝 클래스(`DevEntryExtension`)에 둔다. 이름 · 대상 고르기는 대상 형식에 둔 것과 같다.
 *          모듈이 오르면 그 모듈의 형식을 훑어 줄을 짓고(`ModulePhase::TypesRegistered`), 내리기 전에 뺀다(`ModulePhase::Unloading`).
 *          줄은 `FunctionInfo` · `PropertyInfo` 를 쥐지 않고 부를 때마다 이름으로 찾는다. 내려간 모듈의 줄이 남아도 "형식이 없다" 로 진다.
 *          대상: 컴포넌트는 이름 붙은 오브젝트의 그 형식 컴포넌트(명령은 첫 낱말, 감시 값은 단계의 `target`. 감시 값 단계에 `target` 이 없으면 활성 씬에서 그 형식의
 *          컴포넌트 가운데 오브젝트 번호가 가장 작은 것 — `GameplayDebugTarget` 과 같은 규칙), 서브시스템은 이름이 형식 이름과 같은 것(`kSubsystemName`, 리플렉션 파서가 본다). 인스턴스 주소는 기반을 `void*` 로 넘긴다 — 기반이 객체 맨 앞이라는 것은 `SubsystemCollection::add` · `GameObject::addComponent` 가 지킨다.
 *          정적 감시 함수는 인스턴스 없이 부르고 `target` 을 받지 않는다(씬에서 하나를 고르는 검사를 함수가 지닌다).
 *          감시 함수의 인자는 단계의 `key` 하나다(글에서 바꾼다). `optional<T>` 를 돌려주면 비었을 때 값이 없다. 개발 명령이 `expected<void>` 를 돌려주면 오류 글이 실패 까닭이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FunctionInfo;
    struct TypeInfo;

    /**
     * @class ReflectedDevEntrySubsystem
     * @brief 파일 머리말 참고. 개발 기능 모듈(GameFrameworkDev)의 프로세스 범위 모듈 서브시스템이다. 모듈을 올리고 내리는 스레드 · 게임 스레드에서만 쓴다.
     */
    REFLECT( DevReflect )
    class ReflectedDevEntrySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "ReflectedDevEntrySubsystem", MemoryTag::Reflection );

        /** @brief 반사 함수나 필드 하나에서 지은 개발 명령 또는 감시 값 한 줄입니다. 등록 줄의 글은 이 객체가 든다(주소가 바뀌지 않게 힙에 둔다). */
        struct Entry
        {
            string                      _name;       ///< 명령 · 감시 값 이름
            string                      _usage;      ///< 명령 사용법 한 줄(`game.save [slot]`)
            string                      _help;       ///< 함수 · 필드의 `Tooltip`
            hashed_string               _typeName;   ///< 선언한 형식 이름(찾는 열쇠)
            hashed_string               _memberName; ///< 메서드나 필드를 찾는 이름
            DevCommandRegistration      _command;
            AutomationWatchRegistration _watch{};
            /** @brief `_command` · `_watch` 중 오른 줄의 등록입니다(이름이 겹치거나 명령 레지스트리가 없으면 빈 구독). 줄이 사라질 때 함께 풀린다. */
            Subscription           _registration;
            uint8                  _bComponent : 1; ///< 컴포넌트 형식이다(대상은 이름 붙은 오브젝트)
            uint8                  _bWatch     : 1; ///< 감시 값 줄이다(아니면 명령 줄)
            uint8                  _bProperty  : 1; ///< 필드 감시 값이다(`PROPERTY( Watch )`, 아니면 메서드)
            uint8                  _bWallClock : 1; ///< 벽시계 감시 값이다(`FUNCTION( WallWatch )`)
            uint8                  _bTakesKey  : 1; ///< 감시 함수가 인자 하나를 받는다 — 단계의 `key` 글을 넘긴다
            [[maybe_unused]] uint8 _reserved   : 3;

            Entry() noexcept;
        };

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

    private:
        /** @brief 모듈 @p moduleName 의 형식을 훑어 줄을 짓고 올립니다. 이미 있으면 먼저 뺀다(이 모듈 자신 · 핫 리로드). */
        void addModule( string_view moduleName );
        /** @brief 모듈 @p moduleName 의 줄을 레지스트리에서 빼고 지웁니다. */
        void removeModule( string_view moduleName );
        /**
         * @brief 형식 @p type 이 선언한 메서드 · 필드에서 줄을 짓습니다(기반의 것은 기반 형식의 몫이다). @p bComponent 면 대상(짝 클래스면 그 대상 형식)은 오브젝트의 컴포넌트입니다.
         * @details 레지스트리에 올리지 않는다. 테스트가 짓는 규칙만 본다. 설명(`Tooltip`)이 없거나 수가 아닌 감시 값은 생성 코드가 이미 컴파일에서 막는다.
         */
        FUNCTION( TestCallable )
        static void collectEntries( const TypeInfo& type, bool bComponent, vector<unique_ptr<Entry>>& outListEntry );

    private:
        unordered_map<string, vector<unique_ptr<Entry>>> _mapModuleEntry; ///< 모듈 이름 → 그 모듈 형식에서 지은 줄
        Subscription                                     _typesRegistered;
        Subscription                                     _moduleUnloading;
    };
} // namespace sw
