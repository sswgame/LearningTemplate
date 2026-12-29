/**
 * @file EditorModuleUnloadSubsystem.h
 * @brief 모듈을 내리기 전에 그 모듈의 등록 줄로 만든 에디터 인스턴스와 그 모듈 타입의 기본값 인스턴스를 거둡니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw::editor
{
    /**
     * @class EditorModuleUnloadSubsystem
     * @brief 모듈을 내리기 전에(핫 리로드) 그 모듈의 등록 줄로 만든 패널 · 팝업 · 인스펙터 · 명령 · 확장 서브시스템과, 그 모듈 타입의 기본값 인스턴스를 거둡니다.
     * @details 등록 줄은 모듈을 내리기 전에 차례대로 떨어지고(`ModuleObjectAutoRegister::detach`) 차례마다 엔진이 알린다(`ModulePhase::ObjectsDetached`).
     *          그 자리에서 매니저들을 목록의 세대 번호와 맞춰 빠진 줄의 인스턴스를 종료한다. 기본값 인스턴스는 어느 모듈의 컴포넌트든 될 수 있어 모듈을 내린다는 알림(`ModulePhase::Unloading`)에 모두 지운다.
     *          주소로 고르지 않는다. 맞추는 매니저들을 의존으로 선언하므로 그들보다 먼저 종료 · 소멸한다(구독이 지워진 매니저를 밟지 않는다).
     */
    class EditorModuleUnloadSubsystem final : public EditorSubsystem
    {
    public:
        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "EditorModuleUnloadSubsystem", MemoryTag::Editor );
        EditorModuleUnloadSubsystem();
        ~EditorModuleUnloadSubsystem() override;
        void                    resetToFreshEditor() override {} // 구독뿐이다
        span<const utf8* const> getSubsystemDependencies() const override;
        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        EditorModuleUnloadSubsystem( const EditorModuleUnloadSubsystem& )            = delete;
        EditorModuleUnloadSubsystem& operator=( const EditorModuleUnloadSubsystem& ) = delete;

        /**
         * @brief 확장 서브시스템과 패널, 팝업, 인스펙터, 명령 매니저를 등록 목록과 맞춥니다. 에디터 프레임 앞과 등록 줄을 뗀 자리에서 호출합니다.
         * @details 확장 모듈은 에디터가 뜬 뒤에도 로드되고 언로드된다(핫 리로드). 등록 세대가 같으면 비교 한 번으로 끝난다.
         *          부르는 서브시스템을 바꾸면 의존 목록(`getSubsystemDependencies`, 같은 .cpp)도 고친다.
         */
        static void syncExtensionRegistrations();

    private:
        /** @brief 모듈의 등록 줄을 한 차례 뗐다 — 매니저들을 목록과 맞춘다. */
        void onModuleObjectsDetached( string_view moduleName );
        /** @brief 모듈을 내린다 — 기본값 인스턴스를 지운다(다음에 물을 때 다시 만든다). */
        void onModuleUnloading( string_view moduleName );

    private:
        Subscription _registrationRemovedSubscription;
        Subscription _moduleUnloadingSubscription;
    };
} // namespace sw::editor
