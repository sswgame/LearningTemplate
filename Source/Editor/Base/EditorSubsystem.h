/**
 * @file EditorSubsystem.h
 * @brief 에디터 서브시스템의 공통 기반입니다. 대상(`Client`)을 정해 둡니다.
 * @details 언리얼 `UEditorSubsystem` 에 해당합니다. 에디터 범위가 하위 객체를 `SubsystemCollection` 으로 소유해, 선언된 의존으로 정렬한
 *          순서로 초기화하고 역순으로 종료 · 소멸합니다. 하위 객체는 이 기반을 첫 번째 기반으로 상속하고 이름과, 필요하면 의존 · 초기화 · 종료만 적습니다.
 *          용도(`SW_SUBSYSTEM_NAME` 의 둘째 인자)는 `MemoryTag::Editor` 입니다. 다른 용도를 적으면 `resetAllToFreshEditor` 의 단언이 멈춥니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"

namespace sw::editor
{
    /**
     * @class EditorSubsystem
     * @brief 에디터 하위 객체(에디터 범위가 소유)의 서브시스템 기반입니다. 이름과 용도(`SW_SUBSYSTEM_NAME`)만 반드시 적습니다.
     */
    class EditorSubsystem : public Subsystem
    {
    public:
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;

        /**
         * @brief 새로 띄운 에디터와 같은 자리로 되돌립니다 — 앞 시나리오 단계가 남긴 값(요청 줄 · 선택 · 보기 상태)을 비웁니다. 등록 · 장치 · 디스크와 맞춘 값은 둡니다.
         * @details 자동화 체인의 단계 되돌리기가 `EditorSubsystem::resetAllToFreshEditor` 로 모두 부른다. 순수 가상이라 새 서브시스템은 무엇을 되돌릴지 정해야 컴파일된다 —
         *          되돌릴 목록을 한 파일에 손으로 적으면 새 상태가 빠져, 앞 단계의 뷰 · 기즈모 · 잠금이 다음 단계로 새었다.
         */
        virtual void resetToFreshEditor() = 0;

        /**
         * @brief 창 메시지가 오지 않아도 프레임이 날라야 하는 일(원본 임포트 · 프로브 굽기)이 남았으면 true 입니다. 셸이 이 동안 화면을 깨워 둡니다(`EditorRedrawReason::BackgroundJob`). 기본은 없음입니다.
         * @details 셸은 `isAnyFrameJobPending` 으로 모두 묻는다. 그런 일을 가진 서브시스템을 더할 때 고치는 곳은 그 형식의 재정의 하나다.
         */
        [[nodiscard]] virtual bool hasPendingFrameJob() const { return false; }

        /**
         * @brief 에디터 범위 @p scope 와 매단 자식(확장 모듈)의 초기화된 서브시스템을 초기화의 역순으로 모두 되돌립니다. 확장의 것이 먼저다.
         * @details 에디터 범위는 `EditorSubsystem` 만 소유한다(등록 줄 `SW_EDITOR_SUBSYSTEM` 이 넣는다). 다른 서브시스템이 섞이면 메모리 태그가 달라 멈춘다.
         */
        SW_EDITOR_API static void resetAllToFreshEditor( const SubsystemCollection& scope );
        /** @brief 에디터 범위 @p scope 와 매단 자식(확장 모듈)의 초기화된 서브시스템 하나라도 프레임이 날라야 하는 일을 남겼으면(`hasPendingFrameJob`) true 입니다. */
        [[nodiscard]] SW_EDITOR_API static bool isAnyFrameJobPending( const SubsystemCollection& scope );

        /**
         * @brief 지금 에디터 범위입니다. 셸이 범위를 세우지 않았고 테스트가 건 범위도 없으면 nullptr 입니다.
         * @details 범위를 등록한 스레드(에디터 UI 스레드)에서만 부릅니다. 범위는 락 없이 읽고 쓰므로, 워커가 읽는 동안 종료가 범위를 허물면 해제된 범위를 본다.
         *          그래서 `findSubsystem<T>()` · `getSubsystem<T>()` 도 워커 본문에서 부르지 않는다. 일을 낼 때(호출 스레드) 필요한 서비스를 찾아 값(포인터 · 인자)으로 넘긴다
         *          (`TextureImporter::importTexture` 의 작업 시스템 인자). 다른 스레드의 호출은 모든 구성에서 오류 로그를 남기고 멈춘다.
         */
        SW_EDITOR_API static SubsystemCollection* findEditorScope();
        /** @brief 지금 에디터 범위를 등록합니다(nullptr 이면 해제합니다). 셸이 서브시스템을 넣은 뒤(`ImGuiEditor::initializeEditorScope`) 부릅니다. */
        SW_EDITOR_API static void setEditorScope( SubsystemCollection* pScope );
        /**
         * @brief 에디터 범위의 서브시스템 @p T 입니다. 그 서비스가 등록되지 않았으면(셸 없는 테스트 · 종료 뒤 · 에디터를 켜지 않은 실행) nullptr 입니다.
         * @details 셸이 섰는지를 따로 묻지 않는다 — 쓰는 서비스가 있는지가 곧 "에디터가 있나" 의 답이다(언리얼의 `GEditor` 검사 대신 서브시스템 컬렉션이 없으면 널을 받는 꼴).
         *          View 가 에디터 서비스(명령 · 패널 · 입력 · 버전 관리)를 찾는 창구다. View 는 작업 공간 헤더(`EditorSubsystems.h`)를 보지 않는다(`docs/agents/EditorUI.md` MVVM).
         *          서브시스템마다 같은 몸통의 정적 찾기를 두지 않고 이 하나를 쓴다.
         */
        template <typename T>
        [[nodiscard]] static T* findInEditorScope()
        {
            return ISubsystemLocator::findSubsystemFrom<T>( findEditorScope() );
        }

        /** @brief 에디터 범위(셸 없는 테스트 범위도)의 서브시스템 @p T 입니다. 에디터가 서 있을 때만 부른다 — 없으면 모든 구성에서 멈춘다. */
        template <typename T>
        [[nodiscard]] static T& getInEditorScope()
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( ISubsystemLocator::findSubsystemFrom<T>( findEditorScope() ), SW_FUNCTION_SIGNATURE );
        }

        /**
         * @brief App 이 넘긴 호스트(엔진) 서브시스템 범위입니다(`linkEditorSubsystems`). 없으면 nullptr 입니다. 어느 스레드에서도 부릅니다.
         * @details 에디터 범위를 보지 않으므로 워커가 호스트 서비스를 찾는 길이다(`getSubsystemFrom<T>( findHostSubsystems() )`). `editor::EditorSubsystem::getSubsystem<T>()` 은 에디터 범위를 먼저 봐 에디터 스레드에서만 부른다.
         */
        SW_EDITOR_API static const ISubsystemLocator* findHostSubsystems();
        /** @brief App 이 넘긴 호스트 서브시스템 범위를 연결합니다. 범위는 `unlinkEditorSubsystems` 까지 살아 있어야 합니다(호스트가 소유). */
        static void linkEditorSubsystems( const ISubsystemLocator& hostServices );
        static void unlinkEditorSubsystems();

        /**
         * @brief 에디터 서비스를 찾습니다. 없으면 nullptr 이므로 받는 쪽이 확인해야 합니다.
         * @details 지금 에디터 범위와 그 상위 범위에서 먼저 찾고, 없으면 호스트 서브시스템 범위를 본다. 게임 쪽 `GameInstanceSubsystem::findSubsystem<T>()` 와 계약이 같다.
         *          한쪽만 실패 위치에 assert 를 두면 Debug 에서만 프로세스가 죽는다. 그래서 두 함수 모두 받는 쪽이 널을 검사해야 한다.
         */
        template <typename T>
        [[nodiscard]] static auto* findSubsystem();
        /**
         * @brief 반드시 있어야 하는 에디터 · 호스트 서브시스템 @p T 입니다(`findSubsystem<T>()` 와 같은 순서). 없으면 부른 쪽의 잘못이라 모든 구성에서 오류 로그를 남기고 멈춥니다.
         * @details 에디터가 떠 있으면 늘 있는 서비스(워크스페이스, 씬 관리자, 알림 관리자…)는 `findSubsystem` 으로 받아 nullptr 에서 조용히 돌아가지 말고 이것으로 받는다.
         *          테스트나 도구에서 정말 없을 수 있는 것만 `findSubsystem` 으로 받고, 그 자리에 왜 선택인지 한 줄 적는다.
         */
        template <typename T>
        static auto& getSubsystem();
    };
} // namespace sw::editor
