/**
 * @file PropertyGridViewModel.h
 * @brief 프로퍼티 그리드의 편집 모델입니다 — 대상 값(`EditorPropertyGridTarget`)을 프레임마다 풀어 보이는 프로퍼티마다 값 행(`PropertyValueRow`)을 내고(`gather`),
 *        행 번호로 값을 바꾸는 명령의 한 길입니다. 배치 캐시 · 즐겨찾기 · 기본값 비교 · 펼침 상태 · 행 높이를 듭니다.
 *        ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 절 '프로퍼티 그리드 편집 모델'). 그리기는 View `EditorPropertyGrid` 가 한다.
 * @details 언리얼 `IPropertyHandle` · 유니티 `SerializedProperty` 자리다. 씬 대상은 포인터가 아니라 (선택 범위, 오브젝트 id, 컴포넌트 id) 값이라 대상이 그리는 사이에
 *          사라져도 매달린 포인터가 남지 않는다. 씬 밖 대상(환경설정 · 문서)은 인스턴스 주소와 타입을 그대로 받는다 — 그 주인 패널이 수명을 든다.
 *          인스턴스 · 멤버 주소는 모델의 행 표만 들고 View 에는 행 번호와 값 사본만 나간다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditRequest.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayoutCache.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionInvoke.h"
#include "Foundation/Reflection/TypedAddress.h"

namespace sw
{
    struct EventInfo;
    struct FunctionInfo;
    struct PropertyInfo;
    struct TypeInfo;

    class Component;
    class ComponentHandle;
    class GameObject;
    class GameObjectManager;
    class TypeRegistry;
} // namespace sw

// 인스펙터가 마지막으로 부른 FUNCTION 의 결과입니다: 실패 갈래(`ReflectCallResult`), 부른 대상 수와 실패 수, 첫 성공 대상의 반환값 글. 다중 선택은 같은 메서드를 대상마다 부르므로 결과가 대상 수만큼 온다. 패널은 한 줄(성공이면 반환값, 실패면 첫 실패 갈래와 실패 수/대상 수)만 보인다. 언리얼 Details 의 CallInEditor 는 결과를 보이지 않는다 — 우리는 틀린 인자 · 없는 함수를 삼키지 않으려고 둔다.
namespace sw::editor
{
    /** @brief 마지막 FUNCTION 호출(대상 하나 이상)의 결과입니다. `begin` 으로 비우고 대상마다 `record` 합니다. */
    struct PropertyGridInvokeResult
    {
        string            _methodName;                            ///< 부른 메서드 이름. 비면 아직 부르지 않았다
        string            _returnText;                            ///< 첫 성공 대상의 반환값 글(void 면 빈 글)
        ReflectCallResult _firstFailure{ ReflectCallResult::Ok }; ///< 처음 실패한 대상의 갈래. 모두 성공이면 Ok
        uint32            _targetCount{ 0 };                      ///< 부른 대상 수(그 사이 사라진 대상은 세지 않는다)
        uint32            _failureCount{ 0 };                     ///< 그중 실패한 대상 수
        uint64            _version{ 0 };                          ///< `begin` · `record` 마다 오른다 — 결과 글 캐시(`LocalizedFormatCache`)의 키

        /** @brief 메서드 @p methodName 의 새 호출로 비웁니다. */
        void begin( string_view methodName )
        {
            ++_version;
            _methodName   = string{ methodName };
            _returnText   = {};
            _firstFailure = ReflectCallResult::Ok;
            _targetCount  = 0;
            _failureCount = 0;
        }

        /** @brief 대상 하나의 호출 결과를 더합니다. 반환값 글은 첫 성공 대상의 것만 둔다(다중 선택의 값은 대상마다 다를 수 있다). */
        void record( ReflectCallResult result, const ReflectedValue& returnValue )
        {
            const bool bFirstSuccess = result == ReflectCallResult::Ok && _targetCount == _failureCount;
            ++_version;
            ++_targetCount;
            if ( result != ReflectCallResult::Ok )
            {
                if ( _failureCount == 0 )
                    _firstFailure = result;
                ++_failureCount;
                return;
            }
            if ( bFirstSuccess && returnValue.isEmpty() == false )
                _returnText = returnValue.toText();
        }

        /** @brief 실패한 대상이 하나라도 있으면 true 입니다. */
        bool hasFailure() const { return _failureCount != 0; }
    };

    struct EditorAssetIndexEntry;
    struct PropertyGridCatalogKeyInput;

    template <typename TInput, typename TResult>
    class EditorBackgroundJob;
    class PropertyGridFavorites;
    class PropertyDrawerSubsystem;

    /** @brief 씬 대상의 오브젝트를 찾을 선택 범위입니다. */
    ENUM()
    enum class EditorPropertyGridScope : uint8
    {
        None,           ///< 씬 밖 대상 — `_pInstance` · `_pType` 를 그대로 쓴다
        MainScene,      ///< 활성(메인) 씬의 오브젝트
        FocusedPreview, ///< 지금 겨눈 미리보기 창 선택의 씬 오브젝트
    };

    /**
     * @struct EditorPropertyGridTarget
     * @brief 그리드가 그리고 편집하는 대상 하나의 값입니다. 씬 대상은 (범위, 오브젝트 id, 컴포넌트 id)이고, 씬 밖 대상은 인스턴스 주소와 타입입니다.
     * @details 씬 대상은 `PropertyGridViewModel::beginTarget` 이 그 프레임에 오브젝트 · 컴포넌트를 찾아 인스턴스로 쓴다. 컴포넌트 대상은 그 컴포넌트가 `onPropertyChanged` 를 받고,
     *          오브젝트 대상은 오브젝트가 받는다. 되돌리기의 주인은 언제나 그 오브젝트다.
     */
    struct EditorPropertyGridTarget
    {
        /** @brief 씬 밖 대상의 쓰기 하나(@p apply — 썼으면 true)를 주인이 감쌉니다. 주인의 답이 @p apply 의 답이다. */
        using ApplyEditDelegate = Delegate<bool( const PropertyInfo&, const Delegate<bool()>& apply )>;

        void*                                 _pInstance{ nullptr };                   ///< 씬 밖 대상의 인스턴스. 씬 대상은 비워 둔다
        const TypeInfo*                       _pType{ nullptr };                       ///< 씬 밖 대상의 타입. 씬 대상은 비워 둔다
        uint64                                _objectID{ 0 };                          ///< 씬 대상의 오브젝트 id(되돌리기의 주인)
        uint64                                _componentID{ 0 };                       ///< 씬 대상의 컴포넌트 id. 0 이면 오브젝트 자신의 프로퍼티다
        EditorPropertyGridScope               _scope{ EditorPropertyGridScope::None }; ///< 오브젝트를 찾을 씬
        Delegate<void( const PropertyInfo& )> _onEdited;                               ///< 씬 밖 객체(환경설정, 문서)의 변경을 받는 델리게이트. 씬 대상은 부르지 않는다(게임 단계 적용이 알린다)
        ApplyEditDelegate                     _applyEdit;                              ///< 씬 밖 대상의 쓰기를 감쌀 주인(스냅숏 문서 — 쓰기 전에 전 값을 잡는다, 언리얼 `PreEditChange`). 비면 그리드가 바로 쓴다
        Delegate<bool( const PropertyInfo& )> _isMixed;                                ///< 다중 선택에서 값이 오브젝트마다 다르면 true 이다. 비어 있으면 혼합이 없다
        Delegate<void( vector<Component*>& )> _collectEditTargets;                     ///< 다중 선택에서 편집이 닿는 컴포넌트 전부(주 대상 포함 — 되돌리기 대상). 비어 있으면 주 대상 하나다

        /** @brief @p scope 씬의 오브젝트 @p objectID 의 컴포넌트 @p componentID(0 이면 오브젝트 자신) 대상입니다. */
        static EditorPropertyGridTarget makeSceneTarget( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID );
    };

    /**
     * @class PropertyGridViewModel
     * @brief 프로퍼티 그리드 하나의 편집 모델입니다. 그리드(View)가 하나씩 들고, 대상을 그리는 동안(`beginTarget` ~ `endTarget`) 그 대상에 묶입니다.
     * @details 한 대상을 그리는 차례: `beginTarget` → `gather`(행 표를 다시 짓고 값 행을 채운다) → View 가 행을 그리며 행 번호로 명령을 부른다 → `endTarget`.
     *          행 번호는 그 `gather` 의 행 표 자리라 다음 `gather` · `endTarget` 뒤에는 쓰지 않는다(없는 번호는 명령이 무시한다).
     */
    class SW_EDITOR_API PropertyGridViewModel
    {
    public:
        PropertyGridViewModel();
        ~PropertyGridViewModel();
        PropertyGridViewModel( const PropertyGridViewModel& )            = delete;
        PropertyGridViewModel& operator=( const PropertyGridViewModel& ) = delete;

        // ------------------------------------------------------------------------------
        // 대상
        // ------------------------------------------------------------------------------
        /** @brief @p target 을 풀어 이번 그리기의 대상으로 묶습니다. 씬 대상의 오브젝트 · 컴포넌트가 없거나 타입이 없으면 false 이고 아무것도 묶지 않습니다. */
        [[nodiscard]] bool beginTarget( const EditorPropertyGridTarget& target );
        /** @brief 묶은 대상을 풉니다. 행 표도 비웁니다. */
        void endTarget();
        /** @brief 묶은 대상의 타입입니다(리플렉션 메타 — 메서드 · 이벤트 목록을 그릴 때 읽는다). */
        const TypeInfo* getType() const { return _target._desc._pType; }
        /** @brief 다중 선택 대상이면 true 입니다(`_isMixed` 가 걸렸다). */
        bool isMultiEdit() const { return _target._desc._isMixed.isBound(); }

        // ------------------------------------------------------------------------------
        // 값 행
        // ------------------------------------------------------------------------------
        /**
         * @brief 묶은 대상의 값 행을 모읍니다(@p outState 를 비우고 채운다). 대상 하나를 그리기 전에 한 번 — View 와 모델의 동기화 지점이다.
         * @details 카테고리 머리와 깊이 0 행은 지난 프레임에 잰 높이로 이번 프레임의 자리를 셈해, 보이는 영역(@p params `_window`) 밖이면 값을 채우지 않고 `Skipped` 로 낸다
         *          (`HierarchyViewModel` 과 같은 화면 밖 건너뛰기 — 언리얼 `STreeView` 가상화). 보이는 행은 펼친 자식(구조체 필드 · 컨테이너 원소)까지 값을 채운다.
         *          숨김(`VisibleCondition`) · 검색 · 즐겨찾기 · 바뀐 것만 보기 거르기는 화면 밖 행에도 적용한다(자리 셈이 맞게).
         */
        void gather( const PropertyGridGatherParams& params, PropertyGridViewState& outState );
        /**
         * @brief 행 @p rowID 의 값 자리와 프로퍼티를 찾습니다. 값이 없는 행(카테고리 머리 · 화면 밖)이거나 없는 번호면 false 입니다.
         * @details Model 층의 값 모음(`GameObjectReferencePickerState`)이 행 하나의 값을 읽는 길이다. View 는 부르지 않는다(값은 행에 있다).
         */
        [[nodiscard]] bool tryGetRowValue( uint32 rowID, MutableObjectAddress& outInstance, const PropertyInfo*& pOutProp ) const;
        /** @brief 숫자 행 @p rowID 의 printf 서식입니다 — @p pNumberFormat 에 단위를 붙인다(`PropertyGridLayout::appendUnitSuffix`). 묶음에 든 프로퍼티는 처음 한 번만 짓습니다. */
        const utf8* getOrCreateUnitNumberFormat( uint32 rowID, const utf8* pNumberFormat );
        /** @brief 배치 묶음을 새로 지은 횟수입니다(감시 값 `Editor.InspectorLayoutRebuildCount`). */
        uint32 getLayoutRebuildCount() const { return _layoutCache.getRebuildCount(); }

        // ------------------------------------------------------------------------------
        // 보기만 바꾸는 명령 — 되돌리기 · 씬 dirty 에 남지 않는다
        // ------------------------------------------------------------------------------
        /** @brief 행 @p rowID(카테고리 머리 · 노드)를 펼치거나 접습니다(머리 · 트리 노드의 결과). 다음 `gather` 가 자식을 냅니다. */
        void setRowExpanded( uint32 rowID, bool bExpanded );
        /** @brief 행 @p rowID 가 차지한 높이(자식 포함)를 적어 둡니다. 다음 `gather` 가 화면 밖 행의 자리를 이것으로 셈한다. */
        void setRowHeight( uint32 rowID, float32 height );

        // ------------------------------------------------------------------------------
        // 즐겨찾기
        // ------------------------------------------------------------------------------
        /** @brief 즐겨찾기 집합을 연결합니다. nullptr 이면 끕니다. 집합의 주인은 인스펙터 패널이다. */
        void setFavorites( PropertyGridFavorites* pFavorites ) { _pFavorites = pFavorites; }
        /** @brief 즐겨찾기를 쓰는 그리드이면 true 입니다. */
        bool hasFavorites() const { return _pFavorites != nullptr; }
        /** @brief 키 @p favoriteKey 의 즐겨찾기를 켜고 끄고 바로 저장합니다(언리얼 Details 의 Add to Favorites · Remove from Favorites). */
        void toggleFavorite( string_view favoriteKey );
        /** @brief 메서드 액션 즐겨찾기 집합을 연결합니다. nullptr 이면 끕니다(별을 그리지 않는다). 집합의 주인은 인스펙터 패널이다. */
        void setActionFavorites( PropertyGridFavorites* pActionFavorites ) { _pActionFavorites = pActionFavorites; }
        /** @brief 메서드 액션 즐겨찾기를 쓰는 그리드이면 true 입니다. */
        bool hasActionFavorites() const { return _pActionFavorites != nullptr; }
        /** @brief @p type 의 메서드 @p method 가 액션 즐겨찾기(목록 맨 위 고정)이면 true 입니다. */
        bool isActionFavorite( const TypeInfo& type, const FunctionInfo& method ) const;
        /** @brief @p type 의 메서드 @p method 의 액션 즐겨찾기를 켜고 끄고 바로 저장합니다(에디터 상태 폴더 `InspectorActionFavorites.txt`). */
        void toggleActionFavorite( const TypeInfo& type, const FunctionInfo& method );

        // ------------------------------------------------------------------------------
        // 명령: 값을 바꾸는 한 길. 행 번호로 받아 편집 요청(`PropertyEditRequest`: 경로 · 종류 · 새 값)으로 바꾼다. 씬 대상은 요청을 게임 단계에 넘기고
        // (UI 프레임은 씬 메모리에 쓰지 않는다 — 적용 · 알림은 `EditorCommandSubsystem::requestSceneEdit` 의 실행이 한다), 넘기기 전에 편집 구간을 연다
        // (`PropertyEditTransactionSet::Transaction` — 대상마다 그 프로퍼티의 값 글만 찍는다). 구간은 위젯이 풀리면 한 단계로 오른다. 씬 밖 대상은 바로(주인이 `_applyEdit` 를 걸었으면 그 안에서) 적용하고 `_onEdited` 로 알린다
        // ------------------------------------------------------------------------------
        /**
         * @brief 내장 값 행 @p rowID 에 위젯이 고친 사본 @p value 를 씁니다(`Builtin` 은 그 C++ 타입, `BitField` 는 bool). 끄는 동안 프레임마다 불린다.
         * @details 첫 쓰기가 그 행의 편집 구간을 열고 끄는 동안의 쓰기는 그 구간을 잇는다 — 위젯이 풀린 프레임의 마감이 한 단계로 올린다(`PropertyEditTransactionSet`).
         *          끄는 동안의 값은 프레임마다 요청으로 적용돼 뷰포트에 바로 보이고(언리얼 `InteractiveChange`), 되돌리기는 놓을 때 한 단계다.
         *          벡터 · 행렬 칸은 바뀐 성분만 쓴다(다중 선택의 나머지는 다른 축을 지킨다). 위젯이 고친 축을 알면 @p changeMask(성분 i → 비트 i)로 넘기고,
         *          0 이면 지금 값과 견줘 찾는다(값이 같은 축으로 되돌리는 단추처럼 견줘서는 모르는 경우만 넘긴다). 색 선택기 · 그 밖의 값은 통째다.
         */
        void setRowValue( uint32 rowID, const TaskValue& value, uint64 changeMask = 0 );
        /** @brief 숫자 행 @p rowID 에 저장 단위 값 @p storedValue 를 허용 범위(`Min` · `Max`)로 자른 뒤 씁니다. 되돌리기는 `setRowValue` 와 같다. */
        void setRowNumber( uint32 rowID, float64 storedValue );
        /**
         * @brief 행 @p rowID 에 텍스트 값(`PropertySerializer::formatPropertyText` 형식)을 적용하고 편집으로 기록합니다.
         * @details Reset, Paste Value, 그리기 확장(`IPropertyDrawer`)의 팝업 편집기 · 선택기가 함께 쓴다.
         *          다중 선택은 편집이 닿는 컴포넌트 전부의 값 글을 찍고(`_collectEditTargets`), 게임 단계의 적용이 대상마다 같은 경로에 값 글을 쓴다.
         */
        void setPropertyText( uint32 rowID, string_view text, const utf8* pUndoLabel );
        /** @brief 에셋 경로 행 @p rowID 에 끌어 놓거나 고른 경로 @p path 를 씁니다. 그 칸이 받는 종류(`FileFilter` · `AssetRef<T>` 의 대상 종류)가 아니면 쓰지 않고 false 입니다. */
        bool setAssetPath( uint32 rowID, string_view path );
        /** @brief 행 @p rowID 를 기본값(프리팹 원형, 없으면 CDO)으로 되돌립니다. 다중 선택은 대상마다 제 원형 값입니다. 되돌리기는 한 단계입니다. */
        void resetToDefault( uint32 rowID );
        /** @brief 행 @p rowID 의 값 글(`PropertySerializer::formatPropertyText`)입니다 — Copy Value 가 부른다. 없는 행은 빈 글입니다. */
        string formatPropertyText( uint32 rowID ) const;
        /**
         * @brief 글 @p text 를 행 @p rowID 에 붙여 넣을 수 있으면 true 입니다(R13 — Paste Value 의 켜짐). 값은 바꾸지 않는다.
         * @details 내장 값(수 · 벡터 · bool …)과 열거형은 그 타입의 빈 사본에 읽혀야 한다 — 읽히지 않는 글을 켜 두면 눌러도 아무 일이 없다(유니티의 타입 있는 클립보드가 회색으로 두는 것).
         *          글 칸(`string` · `hashed_string`)은 어떤 글이든 받는다. 그 밖의 타입(구조체 · 컨테이너 · 에셋 참조)은 적용(`PropertySerializer::applyPropertyText`)이 거르고 값은 그대로다.
         *          타입 핸들은 선택기만이 입력 길이라 false 다(`PropertyValueRow::_bPasteAllowed`).
         */
        [[nodiscard]] bool canPasteText( uint32 rowID, string_view text ) const;
        /** @brief 에셋 경로 행 @p rowID 가 경로 @p path 를 받으면 true 입니다(`FileFilter` · `AssetRef<T>` 의 대상 종류 — `setAssetPath` 와 같은 판정). 끄는 동안 놓을 자리를 열기 전에 부른다(R11). */
        [[nodiscard]] bool canAcceptAssetPath( uint32 rowID, string_view path ) const;
        /**
         * @brief 편집 대상의 씬에서 오브젝트 @p objectID 의 컴포넌트 가운데 @p targetTypeName(이나 그 파생)인 첫 컴포넌트의 핸들을 @p outHandle 에 담습니다.
         * @details 계층 행을 타입 핸들 칸에 끌어 놓을 때 쓴다(언리얼 액터 칸 · 유니티 컴포넌트 칸에 오브젝트를 놓으면 그 컴포넌트가 들어가는 것). 없으면 false 이고 값은 그대로다.
         */
        [[nodiscard]] bool tryGetObjectComponent( const hashed_string& targetTypeName, uint64 objectID, ComponentHandle& outHandle ) const;
        /**
         * @brief 열거형 행 @p rowID 를 @p value 로 씁니다. 고르는 순간 바뀌는 콤보라 한 번 쓰기 구간이다(다음 마감에 오른다).
         * @param changeMask 비트 플래그에서 사용자가 만진 비트입니다(다중 선택의 나머지는 다른 비트를 지킨다). 하나만 고르는 열거형은 0(값 전체)입니다.
         */
        void setEnumValue( uint32 rowID, int64 value, uint64 changeMask );
        /** @brief 시퀀스 행 @p rowID 끝에 기본값 원소를 하나 더합니다. */
        void addElement( uint32 rowID );
        /** @brief 시퀀스 행 @p rowID 를 비웁니다. */
        void clearElements( uint32 rowID );
        /** @brief 맵 행 @p rowID 의 @p ordinal 번째 항목을 지웁니다. */
        void removeMapEntry( uint32 rowID, size_t ordinal );
        /** @brief 맵 행 @p rowID 에 키 글 @p keyText 로 기본값 항목을 더합니다. 키를 읽지 못하거나 같은 키가 있으면 아무것도 하지 않습니다. */
        void addMapEntry( uint32 rowID, string_view keyText );
        /** @brief 원소가 곧 키인 시퀀스 행 @p rowID 의 @p index 번째 원소를 글 @p text 로 바꿉니다(지우고 다시 넣는다). */
        void replaceKeyedElement( uint32 rowID, size_t index, string_view text );
        /** @brief 원소가 곧 키인 시퀀스 행 @p rowID 의 @p index 번째 원소를 지웁니다. */
        void removeKeyedElement( uint32 rowID, size_t index );
        /** @brief 원소가 곧 키인 시퀀스 행 @p rowID 에 글 @p text 의 원소를 더합니다. */
        void addKeyedElement( uint32 rowID, string_view text );
        /**
         * @brief 묶은 대상의 FUNCTION @p method 를 인자 @p listArgument 로 부르고 결과(갈래 · 반환값 글)를 `getLastInvokeResult` 에 둡니다. 인자 없는 Run 단추와 Invoke 단추가 같은 길을 씁니다.
         *        부르기는 이름으로 그때 다시 찾는다(`ReflectionInvoke::callByName`) — 모듈을 다시 올려 함수가 사라졌으면 `NotBound`, 인자를 못 바꾸면 `ArgumentMismatch` 다.
         *        다중 선택(`_collectEditTargets`)이면 같은 타입 컴포넌트 전부에 같은 인자로 부르고 되돌리기는 한 단계다(언리얼 Details 의 CallInEditor 와 같다).
         * @details 주인 오브젝트가 있으면 호출을 오브젝트 편집 하나로 감싼다 — 바뀐 것이 있으면 되돌리기 한 단계와 씬 dirty, 없으면 아무것도 남기지 않는다.
         *          Play 중에는 기록 없이 호출한다(`PropertyGridObjectEdit::applyObjectEdit` 와 같은 규칙). 씬 대상의 호출은 게임 단계가 한다(쓰기 명령과 같은 줄 — 결과 글은
         *          같은 프레임의 게임 단계 뒤에 오른다). 씬 밖 대상은 바로 부른다.
         */
        void invokeMethod( const FunctionInfo& method, const vector<ReflectedValue>& listArgument );
        /** @brief 마지막으로 부른 메서드의 결과입니다. 부른 적이 없으면 메서드 이름이 비어 있습니다. */
        const PropertyGridInvokeResult& getLastInvokeResult() const { return *_pLastInvokeResult; }
        /** @brief 묶은 대상의 이벤트 @p event 에 받는 쪽이 걸려 있으면 true 입니다. */
        [[nodiscard]] bool isEventBound( const EventInfo& event ) const;
        /** @brief 묶은 대상의 이벤트 @p event 를 인자 없이 방송합니다. 씬 대상은 게임 단계가 이벤트 이름으로 다시 찾아 방송한다. */
        void broadcastEvent( const EventInfo& event );

        // ------------------------------------------------------------------------------
        // 값 모음 — 팝업 · 콤보가 열린 프레임에만 부른다
        // ------------------------------------------------------------------------------
        /**
         * @brief 에셋 경로 행 @p rowID 의 선택 팝업이 고를 수 있는 에셋을 모읍니다(그 칸이 받는 종류만 — 팝업을 열 때 한 번, 파일 목록을 프레임마다 훑지 않는다).
         * @return 에셋 색인이 아직 차지 않았으면 false 이고 목록은 비어 있습니다 — 다음 프레임에 다시 부릅니다(그리는 스레드는 콘텐츠 트리를 걷지 않는다).
         */
        [[nodiscard]] bool tryCollectAssetEntries( uint32 rowID, vector<EditorAssetIndexEntry>& outListEntry ) const;
        /**
         * @brief 카탈로그 키 행 @p rowID(`CatalogKey<Tag>`)의 콤보가 고를 항목을 워커에서 읽기 시작합니다 — 항목 종류 줄(`DataCatalogKeyTarget`)이 정한 카탈로그 루트의 에셋을 읽는다.
         * @details 콤보를 연 프레임에 한 번 부르고 `takeCatalogKeyEntries` 로 꺼냅니다. 콘텐츠가 그대로면 지난번 결과를 다시 씁니다.
         * @return 표에 그 종류의 줄이 없으면 false 입니다(쿠커도 그 칸을 볼 수 없다).
         */
        [[nodiscard]] bool requestCatalogKeyEntries( uint32 rowID ) const;
        /** @brief `requestCatalogKeyEntries` 의 결과를 이름순으로 @p outListID 에 담습니다. 아직 읽는 중이면 false 이고 목록을 건드리지 않습니다. */
        [[nodiscard]] bool takeCatalogKeyEntries( vector<string>& outListID ) const;
        /**
         * @brief 대상 타입 @p targetTypeName 의 핸들 @p handle 을 편집 대상의 씬에서 풀어 미리보기 글을 돌려주고 @p outState 를 채웁니다(타입 핸들 선택기).
         * @return 미리보기 글. 대상 타입이 레지스트리에 없거나 편집 대상의 씬이 없으면 오류 글이 든 실패이고 @p outState 는 그대로입니다(활성 씬으로 넓히지 않는다).
         */
        [[nodiscard]] expected<string, string> describeComponentHandle( const hashed_string& targetTypeName, const ComponentHandle& handle, PropertyGridHandleState& outState ) const;
        /** @brief 편집 대상의 씬에서 @p targetTypeName 이나 그 파생 컴포넌트를 라벨 순으로 모읍니다. 타입 · 씬이 없으면 비웁니다. */
        void collectComponentChoices( const hashed_string& targetTypeName, vector<PropertyGridComponentChoice>& outListChoice ) const;
        /** @brief 열거형 @p enumTypeName(행의 `_typeName`)의 보이는 선택지를 선언 순서로 모읍니다. 콤보가 열리는 프레임에만 부른다(닫힌 행은 선택지를 짓지 않는다). 모르는 열거형이면 비웁니다. */
        void collectEnumChoices( const hashed_string& enumTypeName, vector<PropertyEnumChoice>& outListChoice ) const;
        /**
         * @brief 이름 출처 @p source(`PROPERTY( NameSource = … )`)의 이름 목록을 모읍니다. 지금 값 @p current 가 목록에 없으면(지운 프로필 · 오타) 맨 끝 항목으로 남겨 조용히 바꾸지 않는다.
         * @return 출처를 알면 true. 모르면 비우고 false 이다(모르는 출처 오류는 `PropertyNameSource::collectNames` 가 로그에 한 번 남긴다).
         */
        [[nodiscard]] static bool collectNameChoices( const hashed_string& source, const hashed_string& current, vector<hashed_string>& outListName );

        // ------------------------------------------------------------------------------
        // 편집 구간 — View 가 위젯 상태를 넘기고 프레임 끝에 마감한다(`PropertyEditTransactionSet`)
        // ------------------------------------------------------------------------------
        /** @brief View: 행 @p rowID 를 그리는 동안 활성 위젯을 그렸습니다(끄는 중 · 치는 중) — 그 행(깊이 0 조상)의 구간이 이어진다. */
        void touchRow( uint32 rowID );
        /**
         * @brief View: 확장 영역(컴포넌트에 바로 쓰는 `IComponentInspector`) — @p scope 씬 오브젝트 @p objectID 의 컴포넌트 @p componentID 영역의 위젯이 활성이면(@p bActive)
         *        구간을 잇고, 처음 활성인 프레임에는 그 컴포넌트 프로퍼티 전부를 찍어 엽니다(@p label 은 되돌리기 이름의 머리). 플레이 중이거나 대상이 없으면 아무것도 하지 않는다.
         */
        void trackComponentRegion( EditorPropertyGridScope scope, uint64 objectID, uint64 componentID, bool bActive, string_view label );
        /**
         * @brief 프레임 끝: 닫힌 구간(풀린 위젯 · 한 번 쓰기 · 그려지지 않은 위젯)을 되돌리기에 남깁니다. 그리드를 쓰는 패널이 그리기를 마친 뒤 한 번 부른다.
         * @details 남기기도 게임 단계에 넘긴다 — 이번 프레임의 쓰기 요청 뒤에 서므로 쓰기가 적용된 값과 견준다.
         */
        void endFrame();

        // ------------------------------------------------------------------------------
        // 창구
        // ------------------------------------------------------------------------------
        /** @brief 프로퍼티 타입별 그리기 확장 관리자입니다(에디터 범위 서브시스템). View 가 작업 공간 헤더를 보지 않고 찾는 길이다. */
        static PropertyDrawerSubsystem& getPropertyDrawerSubsystem();
        /** @brief @p scope 씬의 오브젝트 @p objectID 입니다. 미리보기 범위는 지금 겨눈 미리보기 선택의 씬이고, 겨눈 창이 미리보기가 아니거나 없으면 nullptr 입니다. */
        static GameObject* findGameObject( EditorPropertyGridScope scope, uint64 objectID );
        /** @brief 리플렉션 타입 레지스트리입니다. */
        static const TypeRegistry& getTypeRegistry();

    private:
        /**
         * @struct BoundTarget
         * @brief 이번 그리기에 묶은 대상입니다. `beginTarget` 이 푼 값 하나를 대입하고 `endTarget` 이 빈 값을 대입합니다.
         */
        struct BoundTarget
        {
            EditorPropertyGridTarget _desc{};                ///< 받은 대상. 씬 대상도 찾은 인스턴스 · 타입을 채운다. 쓰기 요청은 포인터가 아니라 범위 · id 로 대상을 다시 찾는다(`submitEdit`)
            Component*               _pComponent{ nullptr }; ///< 컴포넌트 대상(씬 대상만)
            GameObject*              _pObject{ nullptr };    ///< 주인 오브젝트(씬 대상만, 되돌리기의 주인)
            uint64                   _keySalt{ 0 };          ///< 행 키의 씨앗(씬 대상은 범위 · id, 씬 밖 대상은 타입) — 같은 타입의 두 컴포넌트가 펼침 · 높이를 나눠 갖지 않는다

            /** @brief 대상 @p desc 를 풉니다. 씬 대상의 오브젝트 · 컴포넌트가 없거나 인스턴스 · 타입이 없으면 비어 있습니다. */
            static optional<BoundTarget> resolve( const EditorPropertyGridTarget& desc );

            /** @brief 묶은 대상이 있으면 true 입니다(인스턴스와 타입이 함께 있다). */
            bool isBound() const { return _desc._pInstance != nullptr; }
            /** @brief 씬의 컴포넌트나 오브젝트이면 true 입니다. 씬 밖 대상(환경설정 · 문서)은 되돌리기의 주인도 즐겨찾기 키의 타입도 없다. */
            bool isSceneTarget() const { return _pObject != nullptr; }
            /** @brief 다중 선택에서 @p prop 값이 오브젝트마다 다르면 true 입니다. */
            bool isMixed( const PropertyInfo& prop ) const { return _desc._isMixed.isBound() && _desc._isMixed( prop ); }
            /**
             * @brief 주인 오브젝트가 사는 씬의 오브젝트 관리자입니다. 씬 밖 대상이면 nullptr 입니다.
             * @details 타입 핸들 선택기가 편집 대상의 씬을 얻는 길이다. 전역의 활성 씬에서 찾으면 플레이 세션 · 프리팹 편집처럼 그리드 대상과
             *          활성 씬이 다를 때 다른 씬의 컴포넌트가 목록에 섞인다.
             */
            const GameObjectManager* findOwnerManager() const;
            /**
             * @brief @p pInstance 의 기본값 비교 대상입니다. 기본값을 고르는 한 함수입니다(표시 · 바뀐 것만 보기 · 되돌리기).
             * @details 묶은 컴포넌트 자신이면 그 오브젝트가 프리팹 인스턴스일 때 프리팹 원형의 같은 컴포넌트, 아니면 그 타입의 기본 인스턴스(CDO)입니다.
             *          그 밖(중첩 구조체 · 씬 밖 객체)은 비어 있습니다(되돌릴 기본값이 없다).
             */
            ObjectAddress findDefaultInstance( const void* pInstance ) const;
            /** @brief 다중 선택에서 주 대상 말고 편집 · 호출이 닿는 대상들과 그 씬 키입니다(`_collectEditTargets`). 씬 밖 대상 · 단일 선택이면 비워 둡니다. */
            void collectOtherTargets( vector<PropertyEditTarget>& outListOther, optional<SceneKey>& outSceneKey ) const;
        };

        /**
         * @class RowDisplayState
         * @brief 행 키마다 기억하는 펼침과 잰 높이입니다. 대상을 바꿔도 남습니다.
         */
        class RowDisplayState
        {
        public:
            RowDisplayState();

            /** @brief 키 @p key 가 펼쳐져 있으면 true 입니다. 적지 않았으면 @p bDefaultOpen 입니다. */
            bool isExpanded( uint64 key, bool bDefaultOpen ) const;
            /** @brief 키 @p key 를 @p bExpanded 로 적습니다(기본과 같으면 지운다). */
            void storeExpanded( uint64 key, bool bDefaultOpen, bool bExpanded );
            /** @brief 키 @p key 의 잰 높이입니다. 잰 적 없으면 @p defaultHeight 입니다. */
            float32 findHeight( uint64 key, float32 defaultHeight ) const;
            void    storeHeight( uint64 key, float32 height );

        private:
            unordered_map<uint64, float32> _mapHeight;        ///< 행 키 → 지난번에 잰 높이
            unordered_set<uint64>          _uniqueFlippedKey; ///< 펼침 상태가 기본과 다른 행 키
        };

        /** @brief 행 표의 한 줄입니다 — 값 행이 가리키는 값 자리. 이 표만 인스턴스 주소를 든다. */
        struct RowBinding
        {
            MutableObjectAddress       _instance{ nullptr }; ///< 프로퍼티를 가진 객체(원소 · 맵 값은 그 값 자리 — 원소 프로퍼티의 오프셋이 0 이다)
            const PropertyInfo*        _pProp{ nullptr };    ///< 프로퍼티(원소 프로퍼티는 `_layoutCache` 의 것). 카테고리 머리 · 화면 밖 행은 nullptr
            PropertyGridDisplay*       _pDisplay{ nullptr }; ///< 묶음 줄의 표시 정보. 깊이 0 값 행만 갖는다(중첩 필드 · 원소 · 맵 값은 nullptr)
            uint64                     _key{ 0 };            ///< `PropertyValueRow::_key`
            uint32                     _rootRowID{ 0 };      ///< 깊이 0 조상 행 — 알림은 그 프로퍼티로 한다
            uint32                     _parentRowID{ 0 };    ///< 부모 행. 깊이 0 행은 자신이다 — 편집 경로(`tryMakeEditPath`)가 이것으로 올라간다
            uint32                     _ordinal{ 0 };        ///< 원소 · 맵 항목의 자리(경로 마디)
            optional<PropertyPathStep> _child{ nullopt };    ///< 부모 아래 갈래(경로 마디의 종류). 빈 값이고 부모가 있으면 값 자리가 부모와 같다(키 원소)
            uint8                      _bDefaultOpen{ 0 };   ///< 펼침 상태를 적지 않았을 때 펼쳐져 있다(카테고리 머리)
        };

        /** @brief 행 @p rowID 의 행 표 줄입니다. 없으면 nullptr 입니다. */
        const RowBinding* findBinding( uint32 rowID ) const;
        /** @brief 값이 있는 행(프로퍼티 행)이면 그 줄, 아니면 nullptr 입니다. */
        const RowBinding* findValueBinding( uint32 rowID ) const;
        /** @brief 행 하나를 더하고 그 행을 돌려줍니다(저장 공간을 다시 쓴다 — 값은 기본으로 되돌린다). 행 표에도 줄을 더합니다. */
        PropertyValueRow& appendRow( PropertyGridViewState& outState, PropertyRowType type, uint16 depth, uint64 key );
        /**
         * @brief 프로퍼티 @p prop 의 값 행(과 펼친 자식)을 채웁니다.
         * @param rootRowID 깊이 0 조상 행. 깊이 0 행이면 `constant::InvalidIndex::kUint32` 를 넘긴다(자신이 된다).
         * @param bDisabled 편집을 막는다(조상이 막혔거나 `EditCondition` 이 거짓이거나 막힌 컨테이너의 원소).
         * @param pDisplay 묶음 줄의 표시 정보. 묶음 밖(중첩 필드 · 원소 · 맵 값)이면 nullptr 이고 단위를 그때 계산한다.
         */
        void appendValueRow( PropertyGridViewState& outState, MutableObjectAddress instance, const PropertyInfo& prop, uint16 depth, uint32 rootRowID, uint64 key,
                             optional<PropertyPathStep> child, bool bDisabled, PropertyGridDisplay* pDisplay );
        /** @brief 펼친 노드 행 @p rowID 의 자식(구조체 필드 · 원소 · 맵 값)을 채웁니다. */
        void appendChildRows( PropertyGridViewState& outState, uint32 rowID, MutableObjectAddress instance, const PropertyInfo& prop );
        /** @brief 내장 값 행의 사본 · 숫자 범위 · 단위 · 읽기 전용 글을 채웁니다. */
        void fillBuiltinRow( PropertyValueRow& row, MutableObjectAddress instance, const PropertyInfo& prop, const PropertyGridBuiltinValue& builtin, const PropertyGridDisplay* pDisplay );
        /** @brief @p listSource 에서 즐겨찾기한 프로퍼티만 타입 표시 이름 머리 하나로 모아 @p outListGroup 에 둡니다(저장 공간을 다시 쓴다). 하나도 없으면 비웁니다. */
        void keepFavoriteProperties( const TypeInfo& type, const vector<PropertyGridGroup>& listSource, vector<PropertyGridGroup>& outListGroup ) const;
        /** @brief @p listSource 에서 기본값과 다른 프로퍼티만 @p outListGroup 에 둡니다(저장 공간을 다시 쓴다). 다중 선택에서 값이 갈린 프로퍼티는 남깁니다. */
        void keepModifiedProperties( ObjectAddress instance, ObjectAddress defaultInstance, const vector<PropertyGridGroup>& listSource, vector<PropertyGridGroup>& outListGroup );
        /** @brief 기본값과 같은 프로퍼티를 제자리에서 빼고, 남은 것이 없는 카테고리는 머리째 뺍니다. 다중 선택에서 값이 갈린 프로퍼티는 남깁니다. */
        void removeDefaultValued( ObjectAddress instance, ObjectAddress defaultInstance, vector<PropertyGridGroup>& inoutListGroup );
        /** @brief @p item 이 기본값과 다르거나 다중 선택에서 값이 갈렸으면 true 입니다(바뀐 것만 보기 · 기본값 빼기가 함께 쓴다). */
        bool isItemModified( const PropertyGridItem& item, ObjectAddress instance, ObjectAddress defaultInstance ) const;
        /** @brief 키 @p favoriteKey 가 즐겨찾기이면 true 입니다. */
        bool isFavorite( string_view favoriteKey ) const;
        /**
         * @brief 행 @p binding 의 쓰기 요청을 내기 직전입니다 — 씬 대상이면 그 깊이 0 프로퍼티의 편집 구간을 잇거나 엽니다(@p label 은 되돌리기 이름, 비면 프로퍼티 표시 이름).
         * @details 값을 쓰는 명령은 모두 이것을 먼저 부른다("명령 한 길"). 씬 밖 대상 · 플레이 중에는 아무것도 하지 않는다.
         */
        void ensureEditSpan( const RowBinding& binding, string_view label );
        /** @brief 행 @p rowID 의 값 자리까지의 경로(깊이 0 프로퍼티 + 필드 · 원소 · 맵 항목 마디)를 @p outPath 에 채웁니다. 값 행이 아니면 false 입니다. */
        bool tryMakeEditPath( uint32 rowID, PropertyEditPath& outPath ) const;
        /**
         * @brief 행 @p rowID 의 편집 요청 @p request 를 냅니다(경로는 여기서 채운다) — 명령의 한 길이다. 씬 대상은 편집 구간을 열고(@p undoLabel 은 되돌리기 이름,
         *        비면 프로퍼티 표시 이름) 게임 단계에 넘기며, 씬 밖 대상은 바로 적용하고 알린다.
         */
        void submitEdit( uint32 rowID, PropertyEditRequest&& request, string_view undoLabel );
        /** @brief 컨테이너 행 @p rowID 의 편집 하나(종류 @p type, 글 @p text, 고칠 원소 글 @p elementText)를 냅니다. 컨테이너 행이 아니면 아무것도 하지 않습니다. */
        void submitContainerEdit( uint32 rowID, PropertyEditType type, string_view text, string_view undoLabel, string&& elementText = string{} );
        /** @brief 원소가 곧 키인 시퀀스 행의 @p index 번째 원소를 고치거나 지우는 편집입니다 — 순번은 원소 글로 바꿔 담는다. 그런 원소가 없으면 아무것도 하지 않습니다. */
        void submitKeyedElementEdit( uint32 rowID, PropertyEditType type, size_t index, string_view text, string_view undoLabel );

    private:
        BoundTarget                          _target;
        PropertyEditTransactionSet           _editSpans;            ///< 이 그리드의 편집 구간(인스펙터 창마다 따로 닫힌다)
        PropertyGridFavorites*               _pFavorites;           ///< 즐겨찾기 집합. nullptr 이면 즐겨찾기를 쓰지 않는다
        PropertyGridFavorites*               _pActionFavorites;     ///< 메서드 액션 즐겨찾기 집합. nullptr 이면 쓰지 않는다
        PropertyGridLayoutCache              _layoutCache;          ///< 타입 · 확장이 그린 이름 · 검색 글 · 레지스트리 세대마다 지은 묶음과 프로퍼티별 표시 정보
        string                               _scratchUnitFormat;    ///< 묶음 밖 행(컨테이너 원소 · 중첩 필드)의 단위 붙은 서식 — 부를 때마다 다시 짓는다
        vector<PropertyGridGroup>            _listFilteredGroup;    ///< 즐겨찾기 · 바뀐 것만 보기로 거른 묶음(남는 줄만 옮긴다, 저장 공간을 다시 쓴다)
        vector<const PropertyInfo*>          _listDevStateProperty; ///< 이번 `gather` 의 개발 구성 칸(검색 글로 거른 것, 저장 공간을 다시 쓴다)
        vector<RowBinding>                   _listBinding;          ///< 이번 `gather` 의 행 표(행 번호 → 값 자리)
        RowDisplayState                      _rowDisplay;
        unordered_set<uint64>                _uniqueReportedHandle; ///< 선택기를 그릴 수 없다는 오류를 이미 남긴 행 키
        shared_ptr<PropertyGridInvokeResult> _pLastInvokeResult;    ///< 마지막으로 부른 메서드의 결과 — 게임 단계의 호출이 쓰는 결과 칸이라 요청과 함께 나눠 든다(그리드가 먼저 사라져도 칸은 산다)

        /** @brief 카탈로그 키 콤보가 지난번에 모은 항목입니다. 데이터 XML 을 모두 읽는 일이라 태그와 콘텐츠 변경 번호가 같으면 다시 읽지 않는다. */
        struct CatalogKeyCache
        {
            string         _tag;
            uint64         _contentChangeSerial{ 0 };
            bool           _bValid{ false };
            bool           _bReading{ false };
            vector<string> _listID;
        };
        mutable CatalogKeyCache _catalogKeyCache; ///< `requestCatalogKeyEntries` 의 캐시(콘텐츠 감시가 없으면 열 때마다 다시 읽는다)
        /** @brief 카탈로그 키 항목을 읽는 워커 잡 — 처음 요청할 때 짓습니다. */
        mutable unique_ptr<EditorBackgroundJob<PropertyGridCatalogKeyInput, vector<string>>> _pCatalogKeyJob;
    };
} // namespace sw::editor
