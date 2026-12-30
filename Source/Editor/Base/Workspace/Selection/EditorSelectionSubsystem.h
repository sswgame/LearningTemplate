/**
 * @file EditorSelectionSubsystem.h
 * @brief 에디터의 게임오브젝트 및 애셋 다중 선택 상태 관리자 (에디터 범위 소유)
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Engine/Platform/Input/RawInputEvent.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommandStack;
    class Component;
    class GameObject;
    class GameObjectManager;
    class Scene;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorSelectionSubsystem
     * @brief 에디터의 게임 오브젝트와 애셋 다중 선택 상태를 관리합니다.
     * @details 선택은 여러 프레임에 걸쳐 보관하는 참조이므로 핸들(`GameObjectHandle`)로 보관하고, 쓸 때마다 자기 범위의 씬에서 대상을 찾는다(`findObject`).
     *          입력은 `GameObject*` 로 받고, 반환하는 것도 찾은 포인터다. 이번 호출 안에서만 써야 한다. 되돌리기와 플레이 세션 복원은
     *          같은 id 로 오브젝트를 복원하므로 그 뒤에도 선택이 이어진다.
     *
     *          범위: 에디터 범위가 가진 하나(메인 선택)는 편집 중인 씬(`editor::EditorSceneUtil::findGameObject`)과 전역 Undo 스택을 쓴다. 미리보기 창
     *          (`EditorPreviewPanel`)은 자기 인스턴스를 자기 씬과 자기 스택에 묶는다(`linkPreviewScope`).
     *          인스펙터와 기즈모처럼 "지금 대상인 선택" 을 쓰는 곳은 `editor::EditorFocusUtil::getFocusedSelection` 하나로 묻는다. 가장 최근에 바뀌었거나 포커스를 얻은
     *          선택이며, 메인 선택이 바뀌거나 메인 씬 창이 포커스를 얻으면 메인으로 돌아온다. 타입 조회로는 얻지 못한다(`kAccessorOnly`).
     *          `EditorSubsystems.h` 의 세 접근자 중 하나를 골라 호출부에 어느 선택인지 적는다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorSelectionSubsystem : public EditorSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        EditorSelectionSubsystem()                                             = default;
        EditorSelectionSubsystem( const EditorSelectionSubsystem& )            = delete;
        EditorSelectionSubsystem& operator=( const EditorSelectionSubsystem& ) = delete;
        /** @brief 미리보기 씬에 묶인 채 사라지면 바인딩을 해제합니다(`unlinkPreviewScope`). 그래야 목록(`editor::EditorFocusUtil::getPreviewSelections`)에 빈 포인터가 남지 않습니다. */
        ~EditorSelectionSubsystem() override;

        // EditorSubsystem. 에디터 범위가 의존 순서로 초기화하고 역순으로 종료하고 소멸한다.
        /** @brief 서브시스템 이름입니다. 다른 선언의 의존 필드가 이 상수를 가리킵니다. */
        SW_SUBSYSTEM_NAME( "EditorSelectionSubsystem", MemoryTag::Editor );
        /** @brief 타입으로 찾지 못합니다. 메인과 창마다 여럿이므로 `editor::EditorFocusUtil::getMainSceneSelection`, `EditorFocusUtil::getFocusedSelection`, `EditorFocusUtil::findSelectionOf` 로 얻습니다(`kIsAccessorOnlySubsystem`). */
        static constexpr bool kAccessorOnly = true;
        void                  resetToFreshEditor() override;

        // ------------------------------------------------------------------------------
        // 멤버 메서드
        // ------------------------------------------------------------------------------
        /** @brief 오브젝트 하나를 고릅니다. 고른 컴포넌트는 풀립니다(`selectComponent`). */
        void selectObject( GameObject* pObject, SelectionMode mode = SelectionMode::Replace );
        /**
         * @brief 여러 오브젝트를 한 번에 고르고 알림은 한 번만 보냅니다. 여러 개를 고르는 길(전체 선택 · Shift 범위 · 삭제 · 붙여 넣기 · 사각 선택)은 이것만 씁니다.
         * @details 목록 길이 + 선택 수에 비례한다. `selectObject` 를 행마다 부르면 부를 때마다 선택 전체를 풀고(`pruneInvalid`) 알리므로 제곱이 된다
         *          (언리얼 `USelection::BeginBatchSelectOperation` · 유니티 `Selection.objects = 배열` 처럼 한 번 대입이다).
         */
        void selectObjects( const vector<GameObject*>& listSelectedObject, SelectionMode mode = SelectionMode::Replace );
        /**
         * @brief @p pObject 하나와 그 컴포넌트 @p pComp 를 고릅니다. 인스펙터가 그 컴포넌트로 스크롤합니다(`getScrollToComponentID`).
         * @details 오브젝트를 다시 고르거나 주 선택이 바뀌면 컴포넌트 선택은 풀린다. 번호와 함께 씬 파일의 부착 대상과 같은 키(`ComponentStableKey`)를 들어 되돌린 씬에서 다시 찾는다(`refreshAfterRestore`).
         */
        void selectComponent( GameObject* pObject, const Component* pComp );
        /** @brief 고른 컴포넌트의 id 입니다. 없으면 0 입니다. */
        uint64 getSelectedComponentID() const { return _selectedComponentID; }
        /** @brief 컴포넌트 선택만 풉니다(고른 컴포넌트를 지울 때). */
        void clearSelectedComponent();
        /** @brief 인스펙터가 스크롤할 컴포넌트 id 입니다. 스크롤한 쪽이 `clearScrollToComponent` 로 지운다. 없으면 0 입니다. */
        uint64 getScrollToComponentID() const { return _scrollToComponentID; }
        void   clearScrollToComponent() { _scrollToComponentID = 0; }
        /** @brief 씬 오브젝트가 원래 id 로 되돌아온 뒤(Stop) 선택을 잇습니다 — 사라진 것만 빼고(여러 선택 유지), 고른 컴포넌트는 키로 다시 찾습니다. */
        void refreshAfterRestore();
        /** @brief 선택 여부입니다. 정렬 사본의 이분 탐색이라 행마다 불러도 된다(계층 · 프리팹 행 그리기). 사본은 선택이 바뀐 뒤 처음 물을 때 만든다. 에디터 스레드에서만 부릅니다. */
        bool hasObject( const GameObject* pObject ) const;
        /**
         * @brief 선택 차례 · 씬 구조 세대 · 편집 트랜스폼 세대(`getEditTransformGeneration`)를 접은 값입니다. 같으면 선택한 대상과 그 월드 행렬이 그대로입니다. 씬이 없으면 0 이고 견주지 않습니다.
         * @details 선택 전체의 월드 행렬 · 상자를 모으는 뷰포트(기즈모 · 선택 상자)가 안 바뀐 프레임을 건너뛰는 열쇠다. 숨김 · 메시 도착은 담지 않는다.
         */
        uint64 makeSceneDigest() const;
        /**
         * @brief 이 선택의 씬에서 선택에 들지 않은 오브젝트(씬 뷰를 그리는 에디터 카메라)가 스스로 쓴 트랜스폼을 알립니다. @p writeCount 는 그 쓰기가 올린 트랜스폼 세대 수입니다.
         * @details 트랜스폼 세대는 씬에 하나라 카메라를 날리는 프레임마다 올라, 선택 전체의 월드 행렬(기즈모) · 상자(선택 상자)를 선택 수만큼 다시 모았다. 쓴 쪽이 "이 쓰기는 선택과
         *          무관하다" 를 아는 자리에서 알린다 — 그 오브젝트가 선택에 들어 있으면 알리지 않는다(상자가 따라 움직여야 한다).
         */
        void excludeTransformWrites( uint64 writeCount ) { _excludedTransformWrites += writeCount; }
        /** @brief 선택의 씬의 트랜스폼 세대에서 `excludeTransformWrites` 로 알린 쓰기를 뺀 값입니다. 같으면 선택한 대상의 트랜스폼이 그대로입니다. 씬이 없으면 0 입니다. */
        uint64 getEditTransformGeneration() const;
        /** @brief 처음 선택한 오브젝트입니다. 선택이 없거나 사라졌으면 nullptr 입니다. */
        GameObject* getPrimaryObject() const;
        uint64      getPrimaryObjectID() const;
        /** @brief 선택한 순서의 핸들입니다. 사라진 대상이 섞여 있을 수 있으므로, 대상 포인터가 필요하면 `getSelectedObjects` 를 쓰십시오. */
        const vector<GameObjectHandle>& getSelectedHandles() const { return _listSelectedObject; }
        /** @brief 아직 살아 있는 선택 오브젝트를 선택한 순서로 @p outListObject 에 채웁니다(먼저 비웁니다). */
        void getSelectedObjects( vector<GameObject*>& outListObject ) const;
        /** @brief 아직 살아 있는 선택 오브젝트가 하나라도 있으면 true 입니다. 명령 켜짐 검사가 프레임마다 부르므로 목록을 만들지 않는다(`getSelectedObjectCount` 는 사라진 핸들도 센다). */
        bool hasLiveSelectedObject() const;
        /** @brief 살아 있는 선택 가운데 부모가 있는 것이 있으면 true 입니다. 명령 켜짐 검사가 프레임마다 부르므로 선택 차례와 구조 세대가 같으면 지난 답입니다(부모 바꿈은 구조 세대를 올린다). */
        bool hasParentedSelectedObject() const;
        /** @brief 아직 살아 있는 선택 오브젝트의 id 를 선택한 순서로 @p outListID 에 채웁니다(먼저 비웁니다). 프레임을 넘어 드는 쪽(창 상태 · 메뉴)은 포인터 대신 이것을 듭니다. */
        void   getSelectedObjectIDs( vector<uint64>& outListID ) const;
        size_t getSelectedObjectCount() const { return _listSelectedObject.size(); }
        /**
         * @brief 살아 있는 선택에서 조상이 함께 선택된 오브젝트를 뺀 "최상위 집합" 을 선택한 순서로 @p outListObject 에 채웁니다(먼저 비웁니다).
         * @details 옮기기 · 회전 · 정렬 · 스냅 · 복제 · 삭제처럼 오브젝트 묶음을 바꾸는 조작은 이것을 쓴다. 자식은 부모를 따라 바뀌므로 자기 차례에 또 바꾸면
         *          이중 변환 · 이중 복제가 된다(유니티 `Selection.GetTransforms( SelectionMode.TopLevel )` · 언리얼은 부모가 선택된 액터를 이동에서 뺀다).
         *          기즈모가 프레임마다 부르므로 선택 차례와 구조 세대가 같으면 지난번에 거른 핸들만 푼다.
         */
        void getTopLevelObjects( vector<GameObject*>& outListObject ) const;
        /** @brief 선택한 순서로 처음 @p isMatch 가 true 인 살아 있는 오브젝트입니다. 없으면 nullptr 입니다. 프레임마다 "선택 중 첫 대상" 을 찾는 쪽이 쓴다(목록을 만들지 않는다). */
        template <typename Predicate>
        GameObject* findSelectedObject( Predicate&& isMatch ) const
        {
            GameObjectManager* pManager = findObjectManager();
            for ( const GameObjectHandle handle : _listSelectedObject )
            {
                GameObject* pObject = resolveIn( pManager, handle );
                if ( pObject != nullptr && isMatch( *pObject ) )
                    return pObject;
            }
            return nullptr;
        }
        /** @brief 붙은 컴포넌트만 보고 답하는 거르기입니다. 함수 포인터라 잡는 값이 없고, 답이 오브젝트 구조로만 바뀌어야 한다. */
        using StructureFilter = bool ( * )( const GameObject& );
        /**
         * @brief @p hasParts 를 지나는 선택 가운데 선택한 순서로 처음 @p isMatch 가 true 인 오브젝트입니다. 없으면 nullptr 입니다.
         * @details 컴포넌트로 대상을 찾는 창이 프레임마다 부른다. 지나는 핸들(하나도 없다는 답 포함)은 선택 차례와 구조 세대가 같으면 지난 것이라
         *          선택 전체를 다시 훑지 않는다. 실행 중 바뀌는 값은 @p isMatch 에서 본다. @p isMatch 는 이 함수를 다시 부르지 않는다.
         */
        template <typename Predicate>
        GameObject* findSelectedCandidate( StructureFilter hasParts, Predicate&& isMatch ) const
        {
            GameObjectManager* pManager = findObjectManager();
            for ( const GameObjectHandle handle : updateCandidates( hasParts ) )
            {
                GameObject* pObject = resolveIn( pManager, handle );
                if ( pObject != nullptr && isMatch( *pObject ) )
                    return pObject;
            }
            return nullptr;
        }
        /** @brief @p hasParts 를 지나는 선택 가운데 선택한 순서로 처음 것입니다. 없으면 nullptr 입니다. */
        GameObject* findSelectedCandidate( StructureFilter hasParts ) const
        {
            // 돌려주기 직전에 한 번 더 거른다. 틱 중에 뗀 컴포넌트는 해체될 때까지 구조 세대가 오르지 않는다.
            return findSelectedCandidate( hasParts, hasParts );
        }
        /**
         * @brief @p listObject 에서 조상이 함께 든 오브젝트와 nullptr 를 뺀 목록을 원래 순서로 반환합니다. `getTopLevelObjects` 와 같은 거르기이며,
         *        선택이 아니라 id 목록(명령 대상 · 시나리오 인자)으로 오브젝트를 받은 조작이 씁니다.
         */
        static vector<GameObject*> filterTopLevel( const vector<GameObject*>& listObject );

        void selectAsset( string_view assetPath, SelectionMode mode = SelectionMode::Replace );
        /**
         * @brief 여러 에셋을 한 번에 고르고 알림은 한 번만 보냅니다. 여러 개를 고르는 길(되돌리기 복원 등)은 이것만 씁니다.
         * @details `selectObjects` 와 같은 모양이다 — 포함 확인은 정렬 사본의 이분 탐색, 뺀 것은 끝에 한 번 접는다(유니티 `Selection.objects = 배열` 처럼 한 번 대입).
         */
        void                  selectAssets( const vector<string>& listAssetPath, SelectionMode mode = SelectionMode::Replace );
        string_view           getPrimaryAsset() const;
        const vector<string>& getSelectedAssets() const { return _listSelectedAsset; }
        /**
         * @brief 고른 에셋 id 를 @p mapOldToNew(옛 id → 새 id)로 한 번에 바꿉니다(에셋 옮김 — `EditorAssetPathSubsystem::notifyAssetsMoved`). 바뀐 것이 있을 때만 알린다.
         * @details 선택 수에 비례한다(옮긴 수 × 선택 수로 훑지 않는다). 두 id 가 한 새 id 로 모이면 앞 칸 하나만 남긴다.
         */
        void remapAssets( const unordered_map<string, string>& mapOldToNew );

        void clearObjectSelection();
        void clearAll();
        void pruneInvalid();
        /** @brief 선택이 바뀔 때마다 오르는 차례입니다 — 드물게 보는 쪽(HUD 4 Hz)이 그 사이의 바뀜(비웠다 같은 것을 다시 고름)을 놓치지 않는다. */
        uint64 getRevision() const { return _revision; }

        // ------------------------------------------------------------------------------
        // 범위. 메인 선택(묶지 않음) 또는 미리보기 창의 씬과 스택
        // ------------------------------------------------------------------------------
        /**
         * @brief 이 선택을 미리보기 씬 @p scene 과 창의 Undo 스택 @p stack 에 묶습니다. 핸들의 대상은 그 씬에서 찾습니다. 편집 기록은 거래(`EditorTransaction`)가 오브젝트가 사는 씬으로 이 스택을 고른다 — 선택은 되돌리기에 기록하지 않는다.
         * @details 창이 씬을 만든 직후 부르고, 창이 닫힐 때 `unlinkPreviewScope` 로 해제한다. 묶인 동안 씬과 스택은 이 선택보다 오래 살아야 한다.
         */
        void linkPreviewScope( Scene& scene, CommandStack& stack );
        /** @brief 바인딩을 해제하고 선택을 비웁니다. 이 선택이 대상 선택이었으면 메인 선택으로 되돌립니다(`editor::EditorFocusUtil::setFocusedSelection`). */
        void unlinkPreviewScope();
        /** @brief 미리보기 씬에 묶인 선택이면 true 입니다. */
        bool isPreviewScope() const { return _pPreviewScene != nullptr; }
        /** @brief 묶인 창의 Undo 스택입니다. 메인 선택은 에디터 전역 스택(`EditorTransaction`)을 쓰므로 nullptr 입니다. */
        CommandStack* findPreviewCommandStack() const { return _pPreviewStack; }
        /** @brief 이 선택의 오브젝트가 있는 씬입니다. 묶인 미리보기 씬이고, 아니면 편집 중인 씬입니다. 없으면 nullptr 입니다. */
        Scene* getScene() const;
        /** @brief 이 선택의 오브젝트가 사는 씬의 매니저입니다. 핸들을 여럿 푸는 곳은 이것을 한 번 받아 `resolveIn` 을 부른다. 씬이 없으면 nullptr 입니다. */
        GameObjectManager* findObjectManager() const;
        /** @brief @p pManager(`findObjectManager`)에서 핸들을 풉니다. 매니저가 없거나 사라졌으면 nullptr 입니다. */
        static GameObject* resolveIn( GameObjectManager* pManager, GameObjectHandle handle );
        /** @brief 이 선택의 범위에서 핸들 하나가 가리키는 오브젝트를 찾습니다. 사라졌으면 nullptr 입니다. */
        GameObject* findObject( GameObjectHandle handle ) const;

    private:
        /** @brief 지난 답을 낸 때입니다. 선택 차례와 오브젝트 구조 세대가 그대로면 답을 다시 씁니다. */
        struct AnswerKey
        {
            uint64 _revision{ 0 };
            uint64 _structureGeneration{ 0 }; ///< 0 이면 답이 없다(세대는 0 이 아니다)

            /** @brief 지난 답이 유효하면 true 입니다. 아니면 지금을 적고 false 입니다. */
            [[nodiscard]] bool matchOrStore( uint64 revision, GameObjectManager* pManager );
        };
        /** @brief 거르기 하나의 지난 답입니다. */
        struct Candidates
        {
            StructureFilter          _hasParts{ nullptr };
            AnswerKey                _key{};
            vector<GameObjectHandle> _listHandle{};
        };

        FUNCTION( TestCallable )
        void notifyChanged();
        /** @brief 선택의 맨 앞 핸들입니다. 비었으면 빈 핸들입니다. */
        GameObjectHandle getPrimaryHandle() const { return _listSelectedObject.empty() ? GameObjectHandle{} : _listSelectedObject.front(); }
        /** @brief @p hasParts 를 지나는 선택 핸들입니다. 선택 차례나 구조 세대가 바뀌었으면 다시 거릅니다. */
        const vector<GameObjectHandle>& updateCandidates( StructureFilter hasParts ) const;

    private:
        vector<GameObjectHandle> _listSelectedObject; ///< 선택한 순서(주 선택은 맨 앞), 겹침 없음. 바꾸는 쪽은 `_revision` 을 올린다
        PROPERTY( NoSave )
        vector<string> _listSelectedAsset; ///< 고른 순서(주 선택은 맨 앞), 겹침 없음. 오브젝트 선택과 같은 모양
        PROPERTY( NoSave )
        Delegate<void()>                 _onSelectionChanged;
        string                           _selectedComponentKey;         ///< 고른 컴포넌트의 `ComponentStableKey`. 되돌린 씬에서 번호가 바뀌어도 찾는다
        uint64                           _selectedComponentID{ 0 };     ///< 주 선택의 고른 컴포넌트(0 이면 없음)
        uint64                           _scrollToComponentID{ 0 };     ///< `getScrollToComponentID`
        uint64                           _revision{ 0 };                ///< `notifyChanged` · 미리보기 범위를 묶고 풀 때마다 오른다(`getRevision`)
        uint64                           _excludedTransformWrites{ 0 }; ///< `excludeTransformWrites` 로 알린 쓰기의 합(트랜스폼 세대에서 뺀다)
        Scene*                           _pPreviewScene{ nullptr };     ///< 묶인 미리보기 씬(빌림). nullptr 이면 메인 선택이다
        CommandStack*                    _pPreviewStack{ nullptr };     ///< 묶인 창의 Undo 스택(빌림)
        Subscription                     _previewRegistration;          ///< 미리보기 목록 등록(`editor::EditorFocusUtil::registerPreviewSelection`) — 풀리면 목록 · 대상 선택에서 빠진다
        mutable AnswerKey                _parentedKey;                  ///< `_bHasParented` 를 낸 때
        mutable uint8                    _bHasParented{ SW_FALSE };
        mutable uint64                   _sortedRevision{ 0 }; ///< `_listSortedObject` 를 만든 때의 `_revision`
        mutable vector<GameObjectHandle> _listSortedObject;    ///< `_listSelectedObject` 의 정렬 사본(`hasObject`)
        mutable AnswerKey                _topLevelKey;         ///< `_listTopLevel` 을 거른 때
        mutable vector<GameObjectHandle> _listTopLevel;        ///< `getTopLevelObjects` 의 지난 답
        mutable vector<Candidates>       _listCandidates;      ///< `findSelectedCandidate` 의 거르기마다 지난 답
    };
} // namespace sw::editor
