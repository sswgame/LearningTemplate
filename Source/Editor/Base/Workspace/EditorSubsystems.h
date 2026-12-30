/**
 * @file EditorSubsystems.h
 * @brief 에디터 모듈 안에서 서비스를 찾는 `EditorSubsystem::findSubsystem<T>()` · `getSubsystem<T>()` 의 본문과 활성 씬 바로가기입니다. 에디터 범위(`SubsystemCollection`)에서 먼저 찾고, 없으면 호스트(엔진) 서비스 테이블을 봅니다.
 * @details 에디터 범위는 에디터 셸(`ImGuiEditor`)이 소유하고, 서브시스템을 넣은 뒤 "지금 범위" 로 등록한다.
 *          언리얼에서 에디터가 `UEditorSubsystem` 을 보관하는 방식에 해당한다. 셸 없이 도는 테스트는 자기 범위를 만들어
 *          `ScopedEditorScope`(Test/Unit/Editor/Base/Workspace)로 잠시 등록한다. 게임 쪽에서 같은 일을 하는 파일은 `GameSubsystems.h` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw
{
    class CommandStack;
    class Component;
    class ComponentHandle;
    class EngineDefaultAssetsSubsystem;
    class GameObject;
    class GameObjectHandle;
    class GameObjectManager;
    class Scene;
    class SceneKey;
    class Subscription;
} // namespace sw

namespace sw::editor
{
    class EditorSelectionSubsystem;

    /**
     * @brief 에디터 범위에서 타입으로 찾지 못하게 막은 서브시스템이면 true 입니다. 클래스에 `static constexpr bool kAccessorOnly = true;` 를 적어 막습니다(엔진 형식은 아래 특수화).
     * @details 선택처럼 인스턴스가 여럿인 서브시스템이 있다. 메인 씬의 선택과 미리보기 창마다의 선택이 따로 있어 "어느 것" 인지가 중요하다.
     *          타입 조회(`findSubsystem<T>`, `editor::EditorSubsystem::getSubsystem<T>`)는 늘 메인 것을 돌려주므로, 창이 대상인데 메인을 고치는 결함이
     *          새 호출부마다 다시 생긴다. 그래서 조회를 컴파일 단계에서 막고, 의도가 드러나는 접근자(`EditorFocusUtil::getMainSceneSelection`, `EditorFocusUtil::getFocusedSelection`,
     *          `EditorFocusUtil::findSelectionOf`)로만 얻게 한다.
     */
    template <typename T, typename = void>
    struct IsAccessorOnlySubsystem : std::false_type
    {
    };

    template <typename T>
    struct IsAccessorOnlySubsystem<T, std::void_t<decltype( T::kAccessorOnly )>> : std::bool_constant<T::kAccessorOnly>
    {
    };
    /** @brief 임포터 · 색인 · 종류 판정이 워커에서 읽는 기동 설정입니다. 에디터 범위로 찾으면 워커에서 멈추므로 `ISubsystemLocator::getSubsystemFrom<T>( EditorSubsystem::findHostSubsystems() )` 만 남긴다. */
    template <>
    struct IsAccessorOnlySubsystem<EngineDefaultAssetsSubsystem> : std::true_type
    {
    };
    template <typename T>
    inline constexpr bool kIsAccessorOnlySubsystem = IsAccessorOnlySubsystem<std::remove_cv_t<T>>::value;

    template <typename T>
    auto* EditorSubsystem::findSubsystem()
    {
        static_assert( kIsAccessorOnlySubsystem<T> == false, "use the named accessor (EditorFocusUtil::getMainSceneSelection / getFocusedSelection), or ISubsystemLocator::getSubsystemFrom<T>( EditorSubsystem::findHostSubsystems() ) for host settings that workers read" );
        static_assert( SubsystemSlotOf<std::remove_const_t<T>>::kRegistered == false || kSubsystemVisibilityOf<std::remove_const_t<T>> >= SubsystemVisibility::HostOnly,
                       "This engine subsystem is not visible to host modules (its SW_SUBSYSTEM_SLOT is ScopeOnly)" );
        return ISubsystemLocator::findSubsystemFrom<T>( EditorSubsystem::findEditorScope(), EditorSubsystem::findHostSubsystems() );
    }

    template <typename T>
    auto& EditorSubsystem::getSubsystem()
    {
        return ::sw::internal::LowLevelReportUtil::requireNonNull( findSubsystem<T>(), SW_FUNCTION_SIGNATURE );
    }

    /** @brief 지금 편집 중인 씬과 그 오브젝트를 찾습니다. 단계마다 있던 nullptr 검사를 한 번으로 줄여, 실패는 nullptr 하나로 돌려줍니다. */
    struct SW_EDITOR_API EditorSceneUtil
    {
        // ------------------------------------------------------------------------------
        // 활성 씬 바로가기
        //
        // 에디터 코드는 거의 항상 "지금 편집 중인 씬" 과 그 GameObjectManager 를 원한다. 그런데
        // 거기까지 가려면 SceneSubsystem 서비스 → getActiveScene() → getObjectManager() 를 거치며
        // 단계마다 nullptr 을 확인해야 한다. 커맨드와 패널마다 그 검사를 다시 쓰면 한 군데서 빠뜨렸을 때
        // 그 경우에만 조용히 크래시가 난다. 그래서 원하는 것을 호출 한 번으로 반환하고, 실패는 nullptr 하나로 합친다.
        // ------------------------------------------------------------------------------
        /** @brief 지금 편집 중인 씬입니다. 씬이 없으면 nullptr 입니다. */
        static Scene* getActiveScene();

        /** @brief 지금 편집 중인 씬의 GameObjectManager 입니다. 씬이 없으면 nullptr 입니다. */
        static GameObjectManager* getActiveObjectManager();

        /**
         * @brief @p pManager 를 가진 씬을 돌려줍니다. 활성 씬이거나 열린 미리보기 씬이며, 어느 쪽도 아니면 nullptr 입니다.
         * @details 프리팹 경로처럼 오브젝트에 딸린 기록은 활성 씬이 아니라 오브젝트가 있는 씬의 테이블에 둔다. 활성 씬에서 읽으면 미리보기 씬의 오브젝트를 찾지 못한다.
         */
        static Scene* findSceneOf( const GameObjectManager* pManager );

        /** @brief 씬 열쇠(`SceneSubsystem::findSceneKeyOf`)의 씬입니다(`SceneSubsystem::findScene`). 씬 매니저가 없거나 그 씬이 내려졌으면 nullptr 입니다. */
        static Scene* findSceneByKey( SceneKey sceneKey );

        /**
         * @brief 씬 @p pScene 의 오브젝트 @p objectID 입니다. 씬이 nullptr 이거나 id 가 0 이거나 오브젝트가 없거나 지우는 중이면 nullptr 입니다. 에디터는 id 로 오브젝트를 이 함수로만 찾는다.
         * @details 이름으로 대신 찾지 않는다. 같은 이름의 다른 오브젝트를 고치거나 지운 적이 있다(감사 E-12). 지우는 중인 오브젝트는 레지스트리가 거른다(`GameObjectManager::findGameObjectByID`).
         */
        static GameObject* findObjectInScene( const Scene* pScene, uint64 objectID );

        /**
         * @brief 씬 @p pScene 에서 핸들이 가리키는 오브젝트입니다. 씬이 nullptr 이거나 핸들이 비었거나 대상이 사라졌으면(다른 생) nullptr 입니다.
         * @details 미리보기 씬을 가진 ViewModel 이 자기가 놓은 오브젝트(몸 · 바닥 · 미리보기 대상)를 프레임마다 이것으로 찾는다.
         */
        static GameObject* findObjectInScene( const Scene* pScene, GameObjectHandle handle );

        /** @brief 지금 편집 중인 씬의 오브젝트 @p objectID 입니다(`EditorSceneUtil::findObjectInScene( getActiveScene(), … )`). */
        static GameObject* findActiveObject( uint64 objectID );

        /**
         * @brief 미리보기 씬 @p scene 에 보일 대상 오브젝트(`PreviewSubject`)를 만듭니다. 컴포넌트는 부르는 쪽이 붙입니다. 오브젝트 관리자가 없으면 nullptr 입니다.
         * @details 컴포넌트 하나짜리 미리보기 대상(메시 · VFX · 머티리얼)을 놓는 자리다. 프리팹으로 놓는 몸은 `EditorPreviewPrefabSlot` 이 맡는다.
         */
        static GameObject* spawnPreviewSubject( Scene& scene );

        /** @brief @p manager 에서 id 목록의 오브젝트를 같은 차례로 모읍니다(@p outListObject 를 비우고 채운다). 0 · 없는 id 는 건너뜁니다. */
        static void collectObjectsByID( GameObjectManager& manager, span<const uint64> listObjectID, vector<GameObject*>& outListObject );

        /**
         * @brief 지금 편집 중인 씬에서 핸들이 가리키는 오브젝트를 찾습니다. 씬이 없거나 대상이 사라졌으면 nullptr 입니다.
         * @details 에디터가 여러 프레임에 걸쳐 보관하는 참조(선택, 기즈모 대상, 인스펙터 되돌리기)는 모두 핸들이다. 쓸 때마다 이 함수로 대상을 찾는다.
         */
        static GameObject* findGameObject( GameObjectHandle handle );

        // ------------------------------------------------------------------------------
        // 7) 프리팹 인스턴스 경로. 인스턴스 기록은 둘이다 — 씬에 놓은 인스턴스(그 오브젝트가 사는 씬의 `Scene::getGameObjectPrefabPath`)와,
        //    다른 프리팹 인스턴스가 스폰한 중첩 부품(그 씬의 `PrefabInstanceRegistrySubsystem`). "이 오브젝트는 어느 프리팹의 인스턴스인가" 는
        //    `findPrefabPath` 하나로 묻는다. 놓은 인스턴스 기록만 따로 보는 일(복사 · 중첩으로 옮기기)만 `getPlacedPrefabPath` 를 쓴다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 놓은 인스턴스의 프리팹 경로와 그것이 나온 판(`Scene::PlacedPrefab::_sourceHash`)을 오브젝트가 사는 씬(활성 씬이나 미리보기 씬)에 기록합니다. 빈 경로는 연결을 끊습니다. 어느 씬에도 없으면 기록하지 않고 오류 로그를 남깁니다.
         * @details 오브젝트 id 만 받으면 활성 씬으로 읽고 써서 미리보기 창(프리팹 창)의 인스턴스를 놓친다 — 그래서 id 가 아니라 오브젝트를 받는다.
         *          @p loadedOverrideXML 은 사본을 만들 때 원본의 `getPlacedPrefabOverrideXML` 입니다(`Scene::PlacedPrefab::_loadedOverrideXML`).
         */
        static void setPlacedPrefabPath( const GameObject& object, string_view prefabPath, uint64 sourceHash, string_view loadedOverrideXML = {} );
        /** @brief 놓은 인스턴스로 기록된 프리팹 경로입니다(오브젝트가 사는 씬의 테이블). 중첩 부품은 여기 없습니다(`findPrefabPath`). 없으면 빈 문자열입니다. */
        static string_view getPlacedPrefabPath( const GameObject& object );
        /** @brief 놓은 인스턴스가 읽은 덮어쓰기입니다(`Scene::PlacedPrefab::_loadedOverrideXML`). 없으면 빈 문자열입니다. */
        static string_view getPlacedPrefabOverrideXML( const GameObject& object );
        /**
         * @brief @p pObject 가 인스턴스인 프리팹의 경로입니다 — 아직 바깥 인스턴스 아래에 붙은 중첩 부품이면 그 부품의 원본 프리팹, 아니면 놓은 인스턴스 기록입니다.
         * @details 인스펙터의 프리팹 줄 · 계층의 파란 이름 · Apply/Revert 대상 · 프리팹 격리가 모두 이 판정을 쓴다. 프리팹 인스턴스가 아니면 빈 문자열입니다.
         */
        static string_view findPrefabPath( const GameObject* pObject );
        /** @brief @p pObject 가 바깥 프리팹 인스턴스가 스폰한 중첩 부품(아직 그 아래에 붙음)이면 true 입니다. 부품은 연결을 따로 끊을 수 없습니다(바깥 인스턴스가 다시 스폰한다). */
        static bool isNestedPrefabPart( const GameObject* pObject );
        /** @brief @p object 가 나온 프리팹 파일의 판입니다(`findPrefabPath` 와 같은 기록 — 붙은 부품이면 부품 기록, 아니면 놓은 인스턴스 기록). 인스턴스가 아니거나 판을 모르면 0 입니다. */
        static uint64 findPrefabSourceHash( const GameObject& object );
        /** @brief @p object 의 내용을 프리팹의 다른 판에 맞춘 뒤(적용 · 되돌리기 · 퍼뜨리기) 그 판을 기록합니다. 프리팹 인스턴스가 아니면 아무것도 하지 않습니다. */
        static void setPrefabSourceHash( const GameObject& object, uint64 sourceHash );
    };

    /** @brief 포커스 창의 씬 · Undo 스택 · 선택과 씬마다의 선택을 고릅니다. */
    struct SW_EDITOR_API EditorFocusUtil
    {
        // ------------------------------------------------------------------------------
        // 포커스 창의 범위. 미리보기 씬을 가진 툴 창(`EditorPreviewPanel`)이 포커스를 얻으면 자기 씬과 자기 Undo 스택을 등록한다.
        // 등록된 것이 없으면 활성 씬과 엔진의 `CommandStack` 을 쓴다. 언리얼의 애셋 에디터 툴킷이 자기 트랜잭션 맥락을 갖는 것에 해당한다.
        // ------------------------------------------------------------------------------
        /** @brief 툴이 대상으로 삼는 씬입니다. 포커스된 미리보기 창의 씬이고, 없으면 활성 씬입니다(`SceneSubsystem::getFocusedScene`). */
        static Scene* getFocusedScene();

        /**
         * @brief Ctrl+Z 와 Ctrl+Y 가 쓰는 스택입니다. 부르는 순간의 키보드 포커스 창으로 고른다(`IEditorPanelSubsystem::chooseFocusedCommandStack`) — 포커스 패널의 답,
         *        패널이 아닌 창(메뉴 · 팝업) · History 면 앞 포커스 패널의 지금 답, 그 패널이 열려 있지 않으면 엔진의 전역 `CommandStack`, 그것도 없으면 nullptr 입니다.
         */
        static CommandStack* getFocusedCommandStack();

        /**
         * @brief 앞 포커스 패널을 패널 id 로 기억합니다. 패널 관리자가 그린 뒤 포커스 창으로 건다(`EditorPanelCollectionSubsystem::updateFocusedCommandStack`).
         * @details 스택 포인터를 걸지 않는다 — 읽는 순간 그 id 의 열린 패널에 스택을 묻는다(`IEditorPanelSubsystem::chooseFocusedCommandStack`). 스택이 사라지거나 창이 닫혀도 풀 것이 없다.
         */
        static void setFocusedPanel( string_view panelID );

        /**
         * @brief 인스펙터와 기즈모가 대상으로 삼는 선택입니다. 가장 최근에 바뀌었거나 포커스를 얻은 미리보기 창의 선택이고, 없으면 메인 선택(에디터 범위의 `EditorSelectionSubsystem`)입니다.
         * @details 창 포커스가 인스펙터로 옮겨 가도 유지된다. 인스펙터를 누르면 창이 포커스를 잃으므로, 스택처럼 포커스 동안만 등록하면 인스펙터가 쓸 수 없다.
         *          메인 선택이 바뀌거나 창이 닫히면 메인으로 돌아온다(`EditorSelectionSubsystem::notifyChanged`, `unlinkPreviewScope`). 둘 다 없으면 nullptr 다.
         */
        static EditorSelectionSubsystem* getFocusedSelection();

        /** @brief 대상 선택(`EditorFocusUtil::getFocusedSelection`)의 고른 오브젝트들입니다. 대상 선택이 없으면 비어 있습니다(전역 명령 · 확장이 "지금 고른 것" 을 읽는 한 곳). */
        static vector<GameObject*> getFocusedSelectedObjects();

        /**
         * @brief 대상 선택을 정합니다(nullptr 이면 메인 선택). 메인 씬 창(씬 뷰, 계층)이 포커스를 얻으면 nullptr 로 되돌립니다.
         * @details 미리보기 목록에 오른 선택(`EditorFocusUtil::registerPreviewSelection` 의 구독이 살아 있는 것)만 대상이 된다 — 그 구독이 풀리면(창이 닫히거나 선택이 사라지면) 대상도 메인으로 돌아온다.
         *          맨 포인터를 손으로 풀 일이 없다.
         */
        static void setFocusedSelection( EditorSelectionSubsystem* pSelection );

        // ------------------------------------------------------------------------------
        // 선택을 얻는 경로. `EditorSelectionSubsystem` 은 타입으로 찾지 못한다(`kIsAccessorOnlySubsystem`). 호출부마다 어느 선택인지 이름으로 적는다.
        //   getMainSceneSelection : 메인 씬(활성 씬)의 선택. 메인 월드를 보여 주는 창(씬 뷰, 계층, 맵 검사)과 셀프테스트 감시 값이 쓴다.
        //   getFocusedSelection   : 지금 대상인 창의 선택. 인스펙터와 전역 명령(삭제, 복제, 정렬, 붙여넣기)이 쓴다.
        //   findSelectionOf       : 오브젝트가 있는 씬의 선택. 오브젝트를 받아 고치는 명령(지운 것을 선택에서 빼기, 복제본 고르기)이 쓴다.
        // ------------------------------------------------------------------------------
        /** @brief `EditorFocusUtil::getMainSceneSelection` 과 같되 에디터 범위에 없으면(에디터를 켜지 않은 실행 · 감시 값 · 종료 뒤) nullptr 입니다. */
        [[nodiscard]] static EditorSelectionSubsystem* findMainSceneSelection();

        /** @brief 메인 씬의 선택(에디터 범위의 `EditorSelectionSubsystem`)입니다. 에디터 범위에 없으면 부른 쪽의 잘못이라 `SW_ASSERT` 로 멈춥니다. */
        static EditorSelectionSubsystem& getMainSceneSelection();

        /**
         * @brief @p manager 의 씬에 묶인 선택입니다. 미리보기 씬이면 그 창의 선택, 활성 씬이면 메인 선택이고, 테스트가 따로 만든 씬처럼 어느 쪽도 아니면 nullptr 입니다.
         * @details 오브젝트를 받아 고치는 명령은 포커스를 묻지 않고 대상이 있는 씬으로 선택을 고른다. 그래서 창이 대상으로 삼는 것과 명령이 받은 대상이 달라도 어긋나지 않는다.
         */
        static EditorSelectionSubsystem* findSelectionOf( const GameObjectManager& manager );

        /** @brief 미리보기 씬에 묶인 선택들입니다(`EditorSelectionSubsystem::linkPreviewScope` 가 넣고 `unlinkPreviewScope` 가 뺀다). */
        static const vector<EditorSelectionSubsystem*>& getPreviewSelections();

        /**
         * @brief 미리보기 씬에 묶인 선택을 목록에 넣고 그 등록의 구독을 돌려줍니다. 구독이 풀리면(놓거나 선택이 사라지면) 목록에서 빠지고, 대상 선택이었으면 메인으로 돌아온다.
         * @details `EditorSelectionSubsystem` 만 부르고 그 멤버로 든다 — 수명이 형식으로 묶여 빈 포인터가 목록 · 대상에 남는 길이 없다. 에디터 범위가 없으면(테스트 · 종료) 빈 구독이다.
         */
        [[nodiscard]] static Subscription registerPreviewSelection( EditorSelectionSubsystem& selection );
    };
} // namespace sw::editor
