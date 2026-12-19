/**
 * @file Editor/Common/EditorSubsystem.h
 * @brief 에디터 서브시스템의 공통 기반입니다. 대상(`Client`) · 메모리 태그(`Editor`)를 정해 둡니다.
 * @details 언리얼 `UEditorSubsystem` 에 해당합니다. 에디터 범위가 하위 객체를 `SubsystemCollection` 으로 소유해, 선언된 의존으로 정렬한
 *          순서로 초기화하고 역순으로 종료 · 소멸합니다. 하위 객체는 이 기반을 첫 번째 기반으로 상속하고 이름과, 필요하면 의존 · 초기화 · 종료만 적습니다.
 *          초기화는 호스트의 `Editor` 메모리 범위를 벗어나 서브시스템의 태그 아래에서 돌므로 태그를 여기서 `Editor` 로 고정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/EngineSubsystemHost.h"

namespace sw::editor
{
    /**
     * @class EditorSubsystem
     * @brief 에디터 하위 객체(에디터 범위가 소유)의 서브시스템 기반입니다. 이름(`getSubsystemName`)만 반드시 적습니다.
     */
    class EditorSubsystem : public Subsystem
    {
    public:
        SubsystemHostMask          getSubsystemHost() const override { return EngineSubsystemHost::kClient; }
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::Editor;

        /**
         * @brief 새로 띄운 에디터와 같은 자리로 되돌립니다 — 앞 시나리오 단계가 남긴 값(요청 줄 · 선택 · 보기 상태)을 비웁니다. 등록 · 장치 · 디스크와 맞춘 값은 둡니다.
         * @details 자동화 체인의 단계 되돌리기가 `EditorSubsystem::resetAllToFreshEditor` 로 모두 부른다. 순수 가상이라 새 서브시스템은 무엇을 되돌릴지 정해야 컴파일된다 —
         *          되돌릴 목록을 한 파일에 손으로 적으면 새 상태가 빠져, 앞 단계의 뷰 · 기즈모 · 잠금이 다음 단계로 새었다.
         */
        virtual void resetToFreshEditor() = 0;

        /**
         * @brief 에디터 범위 @p scope 가 소유한 서브시스템을 넣은 순서의 역순으로 모두 되돌립니다. 상태 저장소가 맨 먼저 들어가 맨 나중에 되돌아간다.
         * @details 에디터 범위는 `EditorSubsystem` 만 소유한다(셸의 조립점 `EditorBuiltinSubsystems::install` 이 넣는다). 다른 서브시스템이 섞이면 메모리 태그가 달라 멈춘다.
         *          확장이 기여한 서브시스템은 그 소유자(`EditorExtensionHostSubsystem`)가 이어서 되돌린다.
         */
        SW_EDITOR_API static void resetAllToFreshEditor( const SubsystemCollection& scope );
    };
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 지금 에디터 범위입니다. 셸이 범위를 세우지 않았고 테스트가 건 범위도 없으면 nullptr 입니다.
     * @details 범위를 등록한 스레드(에디터 UI 스레드)에서만 부릅니다. 범위는 락 없이 읽고 쓰므로, 워커가 읽는 동안 종료가 범위를 허물면 해제된 범위를 본다.
     *          그래서 `findSubsystem<T>()` · `getSubsystem<T>()` 도 워커 본문에서 부르지 않는다. 일을 낼 때(호출 스레드) 필요한 서비스를 찾아 값(포인터 · 인자)으로 넘긴다
     *          (`TextureImporter::importTexture` 의 작업 시스템 인자). 다른 스레드의 호출은 모든 구성에서 오류 로그를 남기고 멈춘다.
     */
    SW_EDITOR_API SubsystemCollection* findEditorScope();
    /**
     * @brief 에디터 셸이 세운 범위(와 그 아래 테스트 범위)에서 도는 중이면 true 입니다. 셸이 범위를 세우기 전 · 내린 뒤와, 셸 없이 범위만 건 테스트(`ScopedEditorScope`)는 false 다.
     * @details 셸이 자기 범위에 자신(`ImGuiEditor`)을 건다. 언리얼의 `GEditor != nullptr` 검사 자리다. 셸이 서 있어야 도는 곳(그리기 · 패널 · 명령)은 확인 없이
     *          서비스를 `getSubsystem<T>()` 로 받고, 셸 없이도 부르는 정상 경로(종료 정리 · 셸 없는 테스트 · 감시 값)가 이것으로 먼저 가른다.
     */
    [[nodiscard]] SW_EDITOR_API bool isEditorShellActive();

    /**
     * @brief 셸이 떠 있으면 에디터 범위의 서브시스템 @p T, 아니면(셸 없는 테스트 · 종료 뒤 · 감시 값) nullptr 입니다.
     * @details View 가 에디터 서비스(명령 · 패널 · 입력 · 버전 관리)를 찾는 창구다. View 는 작업 공간 헤더(`EditorSubsystems.h`)를 보지 않는다(`docs/agents/EditorUI.md` MVVM).
     *          서브시스템마다 같은 몸통의 정적 찾기를 두지 않고 이 하나를 쓴다.
     */
    template <typename T>
    [[nodiscard]] T* findInEditorScope()
    {
        return isEditorShellActive() ? findSubsystemFrom<T>( findEditorScope() ) : nullptr;
    }

    /** @brief 에디터 범위(셸 없는 테스트 범위도)의 서브시스템 @p T 입니다. 에디터가 서 있을 때만 부른다 — 없으면 모든 구성에서 멈춘다. */
    template <typename T>
    [[nodiscard]] T& getInEditorScope()
    {
        T* const pFound = findSubsystemFrom<T>( findEditorScope() );
        if ( pFound == nullptr )
            ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
        return *pFound;
    }
} // namespace sw::editor
