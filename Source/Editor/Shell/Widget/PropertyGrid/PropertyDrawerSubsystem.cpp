#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/PropertyDrawerSubsystem.h"

#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagID.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Dev/Tools/Validation/PropertyNameSource.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexEntry.h"
#include "Editor/Base/Commands/EditorCommandIDs.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/PropertyGrid/DeclaredNameCombo.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridBuiltinValue.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridComponentChoice.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetRefBase.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace sw::editor
{
    span<const utf8* const> PropertyDrawerSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorPanelCollectionSubsystem::kSubsystemName };
        return kArrDependency;
    }

    namespace
    {
        constexpr float32 kAssetButtonCount   = 3.0f; ///< 입력란 옆 단추 수
        constexpr float32 kAssetPickerColumns = 43.0f;
        constexpr float32 kAssetPickerLines   = 14.0f;

        /** @brief 속성 값 칸의 숨은 id 입니다. 이름표는 행 앞 열(`drawPropertyRowLabel`)에 있다. */
        constexpr EditorWidgets::WidgetID kValueWidgetID = SW_WIDGET_ID( "##value" );

        /** @brief 애셋 경로 필드에서 이번 프레임에 일어난 일을 나타냅니다. */
        ENUM()
        enum class AssetFieldAction : uint8
        {
            None,
            Dropped, ///< 드래그 앤 드롭이나 선택 팝업으로 경로가 들어왔다
            Cleared, ///< 지우기 버튼을 눌렀다
        };

        /** @brief 에셋 선택 팝업의 상태입니다. 위젯 하나가 열린 팝업 하나의 상태를 든다(열린 팝업은 한 번에 하나다). */
        struct AssetPickerState
        {
            vector<EditorAssetIndexEntry>          _listEntry;      ///< 팝업을 열 때 한 번 모은 에셋이다(`_bCollected`). 파일 목록을 프레임마다 스캔하지 않는다
            vector<uint32>                         _listShownIndex; ///< 검색에 맞는 `_listEntry` 자리. 검색 글이 바뀔 때만 다시 거른다(에셋 수천 개)
            fixed_string<constant::buffer::kMax64> _search;
            fixed_string<constant::buffer::kMax64> _shownSearch; ///< `_listShownIndex` 를 거른 검색 글
            bool                                   _bShownStale{ true };
            bool                                   _bCollected{ false }; ///< `_listEntry` 를 모았다(에셋 색인의 첫 스캔 전에는 프레임마다 다시 묻는다)

            /** @brief 에셋을 다시 모았거나 검색 글이 바뀌었으면 보일 자리를 다시 거릅니다. */
            void refreshShown()
            {
                if ( _bShownStale == false && string_view{ _shownSearch.c_str() } == string_view{ _search.c_str() } )
                    return;
                _bShownStale = false;
                _shownSearch = _search;
                _listShownIndex.clear();
                const EditorListFilter filter{ _search.c_str() };
                for ( uint32 index = 0; index < static_cast<uint32>( _listEntry.size() ); ++index )
                {
                    const EditorAssetIndexEntry& entry = _listEntry[index];
                    if ( filter.matchesAny( { string_view{ entry._path }, string_view{ entry._title } } ) )
                        _listShownIndex.push_back( index );
                }
            }
        };

        class BuiltinPropertyBase : public IPropertyDrawer
        {
        protected:
            void showTooltipIfHovered( const PropertyValueRow& row )
            {
                EditorWidgets::drawTooltip( row._tooltip.c_str() );
            }
            /** @brief 읽기 전용 값을 흐린 글로 그립니다(언리얼 Details 의 읽기 전용 칸). 이름표는 행 앞 열에 있다 — 글 위젯은 `##` 를 숨기지 않아 숨은 id 를 그리면 그대로 보인다. */
            void drawReadOnlyText( const PropertyValueRow& row, const utf8* pValue )
            {
                ImGui::TextDisabled( "%s", pValue != nullptr ? pValue : "" );
                showTooltipIfHovered( row );
            }
            /** @brief 색 편집 플래그입니다. `ColorHDR` 이면 1 을 넘는 값을 받습니다. */
            ImGuiColorEditFlags getColorFlags( const PropertyValueRow& row ) const
            {
                return ImGuiColorEditFlags_Float | ( row._bColorHDR != SW_FALSE ? ImGuiColorEditFlags_HDR : ImGuiColorEditFlags_None );
            }
            /** @brief 값 행의 사본이 그 C++ 타입이면 그 자리, 아니면 nullptr 입니다(모델이 같은 표 줄로 채웠다 — 크기로 한 번 더 가린다). */
            template <typename T>
            static const T* findRowValue( const PropertyValueRow& row )
            {
                return row._value.getStoredSize() == sizeof( T ) ? row._value.getPointer<T>() : nullptr;
            }

            /** @brief 비트필드는 포인터를 잡을 수 없으므로 모델이 값으로 읽어 bool 사본을 준다. 정수 계열과 bool 이 같은 체크박스를 씁니다. */
            bool drawBitFieldCheckbox( const PropertyValueRow& row, PropertyGridViewModel& model )
            {
                const bool* pValue = findRowValue<bool>( row );
                if ( pValue == nullptr )
                    return true;
                if ( row._bReadOnly != SW_FALSE )
                {
                    drawReadOnlyText( row, *pValue ? "true" : "false" );
                    return true;
                }
                bool       bValue   = *pValue;
                const bool bChanged = EditorWidgets::drawToggle( { EditorToggleType::Checkbox, _pLabel, &bValue } );
                showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ bValue } );
                return true;
            }

            /**
             * @brief 애셋 경로 필드의 틀(입력란, 드롭 대상, 지우기 버튼)을 그립니다.
             * @details 입력란만 호출하는 쪽이 그린다. `string` 은 키 입력마다 반영하고, `hashed_string` 은 Enter 로 확정한다.
             *          키 입력마다 인턴하면 그 문자열이 모두 테이블에 남기 때문이다. 드롭과 지우기의 처리도 호출하는 쪽이 한다(받는 종류는 모델이 가린다 — `setAssetPath`).
             */
            template <typename DrawInputFn>
            AssetFieldAction drawAssetPathField( DrawInputFn&& drawInput, const PropertyValueRow& row, PropertyGridViewModel& model, string_view currentPath, string& outDroppedPath )
            {
                const float32    kButtonWidth = ImGui::GetFrameHeight();
                AssetFieldAction action       = AssetFieldAction::None;

                ImGuiLastItemData inputItem{};
                {
                    const ScopedEditorID idScope( _pLabel );
                    const float32        itemWidth      = ImGui::CalcItemWidth();
                    const float32        buttonsWidth   = ( kButtonWidth + ImGui::GetStyle().ItemSpacing.x ) * kAssetButtonCount;
                    constexpr float32    kMinFieldWidth = 10.0f; ///< 단추 셋을 빼고도 입력란에 남아야 하는 최소 폭
                    ImGui::SetNextItemWidth( ( itemWidth > buttonsWidth + kMinFieldWidth ) ? itemWidth - buttonsWidth : itemWidth );
                    // 칸 앞에 그 에셋의 종류 아이콘을 종류 색으로 둔다(빈 칸 · 모르는 종류는 흐린 파일 아이콘) — 경로를 읽지 않아도 무슨 에셋인지 보인다(언리얼 에셋 칸의 썸네일 자리).
                    // 위에서 건 입력란 폭에서 아이콘 몫이 빠진다.
                    EditorWidgets::drawAssetTypeIcon( currentPath );

                    drawInput( "##assetInput" );
                    inputItem = ImGui::GetCurrentContext()->LastItemData;

                    // 받는 종류(모델의 `canAcceptAssetPath`)가 아니면 놓을 자리를 열지 않는다 — 강조하지 않고 끄는 쪽이 금지 표시를 한다(R11).
                    string                     draggedPath;
                    EditorInputGUI::DropResult drop{};
                    const bool                 bRefused = EditorWidgets::peekAssetDrag( draggedPath ) && model.canAcceptAssetPath( row._rowID, draggedPath ) == false;
                    if ( bRefused == false && EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset } }, drop ) )
                    {
                        outDroppedPath = drop._name;
                        action         = AssetFieldAction::Dropped;
                    }

                    // 선택 팝업이다(언리얼의 에셋 피커, 유니티의 Object Picker). 그 칸이 받는 종류만 모델이 모아 주고(`tryCollectAssetEntries`), 여기서는 검색으로 거른다.
                    EditorChrome::sameLineIfFits( kButtonWidth );
                    if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( SW_EDITOR_ICON( "Search" ), EditorSize{ EditorWidth::measured( kButtonWidth ), EditorHeight::inherit() } ) ) )
                    {
                        _assetPicker._search.clear();
                        _assetPicker._listEntry.clear();
                        _assetPicker._bCollected  = false;
                        _assetPicker._bShownStale = true;
                        EditorInputGUI::openPopup( "AssetPicker" );
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "PickAsset" ) );
                    EditorAutomationTags::recordFormat( "inspector.assetPicker.%#", row._propName.c_str() );
                    if ( const ScopedEditorPopup popupScope = EditorInputGUI::beginPopup( "AssetPicker" ) )
                    {
                        AssetPickerState& picker = _assetPicker;
                        if ( ImGui::IsWindowAppearing() )
                            ImGui::SetKeyboardFocusHere();
                        EditorChrome::setNextItemWidthColumns( kAssetPickerColumns );
                        const bool bEnter = EditorWidgets::drawHintField( "##pickerSearch", picker._search, SW_LOCKEY( "EditorInspector", "SearchAssetsHint" ), "inspector.assetPicker.search", true )._bSubmitted;
                        if ( picker._bCollected == false && model.tryCollectAssetEntries( row._rowID, picker._listEntry ) )
                        {
                            picker._bCollected  = true;
                            picker._bShownStale = true;
                        }
                        picker.refreshShown();
                        const ScopedEditorChild childScope = EditorWidgets::beginChild( "##pickerList", EditorSize{ EditorWidth::columns( kAssetPickerColumns ), EditorHeight::lines( kAssetPickerLines ) } );
                        // Enter 는 맞는 첫 에셋을 고른다 — 그 줄이 스크롤 밖이어도 같다.
                        if ( bEnter && picker._listShownIndex.empty() == false )
                        {
                            outDroppedPath = picker._listEntry[picker._listShownIndex.front()]._path;
                            action         = AssetFieldAction::Dropped;
                            ImGui::CloseCurrentPopup();
                        }
                        EditorVirtualList virtualList( static_cast<int32>( picker._listShownIndex.size() ) );
                        while ( virtualList.step() )
                        {
                            for ( int32 shownIndex = virtualList.getBegin(); shownIndex < virtualList.getEnd(); ++shownIndex )
                            {
                                const EditorAssetIndexEntry& entry = picker._listEntry[picker._listShownIndex[static_cast<size_t>( shownIndex )]];
                                // 줄 앞의 아이콘은 그 에셋의 종류다 — 여러 종류를 받는 칸(DataPath)의 목록에서 종류를 가린다
                                if ( EditorWidgets::drawSelectable( { EditorThemeUtil::makeIconLabel( EditorThemeUtil::getAssetIconForPath( entry._path ), entry._path.c_str() ), entry._path == currentPath } ) )
                                {
                                    outDroppedPath = entry._path;
                                    action         = AssetFieldAction::Dropped;
                                    ImGui::CloseCurrentPopup();
                                }
                            }
                        }
                        if ( picker._bCollected == false )
                            ImGui::TextDisabled( "%s", SW_LOCKEY( "EdCommon", "QuickOpenIndexing" ) );
                        else if ( picker._listShownIndex.empty() )
                            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorInspector", "NoMatchingAssets" ) );
                    }

                    // 콘텐츠 브라우저에서 보기. 언리얼의 Browse to Asset 에 해당한다
                    EditorChrome::sameLineIfFits( kButtonWidth );
                    {
                        const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( currentPath.empty() );
                        if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( SW_EDITOR_ICON( "FolderOpen" ), EditorSize{ EditorWidth::measured( kButtonWidth ), EditorHeight::inherit() } ) ) )
                            (void)EditorCommandSubsystem::executeOnAsset( EditorCommandIDs::kAssetBrowseTo, currentPath ); // 창은 그 명령이 연다(이 그리드는 패널을 모른다). 디스크에 없는 에셋이면 명령이 꺼져 있다
                    }
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ShowInContentBrowser" ) );

                    EditorChrome::sameLineIfFits( kButtonWidth );
                    if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( EditorThemeUtil::makeStableLabel( SW_EDITOR_ICON( "Close" ), "clear" ), EditorSize{ EditorWidth::measured( kButtonWidth ), EditorHeight::inherit() } ) ) )
                        action = AssetFieldAction::Cleared;
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EditorInspector", "ClearAssetReference" ) );
                }
                // 이 묶음의 "마지막 항목" 은 입력란이다(BeginMenu 가 메뉴 머리로 되돌리는 것과 같다). 지우기 단추로 두면 뒤의 값 표시(`inspector.property.*`) · 툴팁 이 모두 단추를 봤다.
                ImGui::GetCurrentContext()->LastItemData = inputItem;
                return action;
            }

            /** @brief 끌어 놓기 · 지우기 단추의 결과를 모델에 돌려줍니다. 처리했으면 true 입니다(입력란의 글 편집은 쓰지 않는다). */
            static bool applyAssetFieldAction( AssetFieldAction action, const PropertyValueRow& row, PropertyGridViewModel& model, const string& droppedPath )
            {
                // 받는 종류(`FileFilter` · `AssetRef<T>` 의 대상 종류)가 아니면 모델이 받지 않는다. 드롭, 선택, 지우기는 모델 명령이라야 알림과 되돌리기에 남는다.
                if ( action == AssetFieldAction::Dropped )
                {
                    (void)model.setAssetPath( row._rowID, droppedPath );
                    return true;
                }
                if ( action == AssetFieldAction::Cleared )
                {
                    model.setPropertyText( row._rowID, "", "Clear Asset" );
                    return true;
                }
                return false;
            }

        protected:
            const utf8*      _pLabel = "##value";
            AssetPickerState _assetPicker{}; ///< 이 위젯의 에셋 선택 팝업 상태
        };

        /**
         * @brief 값 사본이 C++ 타입 @p T 인 내장 칸의 틀입니다. 비트필드 · 빈 사본 · 읽기 전용을 여기서 한 번 처리하고 편집만 `drawTyped` 에 맡긴다.
         * @details 비트필드는 정수 · bool 칸에만 생긴다(모델의 `fillBuiltinRow`). 글 칸의 읽기 전용은 값 글(`_valueText`, 512 바이트로 자른다) 대신 사본을 그대로 보인다.
         */
        template <typename T>
        class TypedProperty : public BuiltinPropertyBase
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                if ( row._type == PropertyRowType::BitField )
                    return drawBitFieldCheckbox( row, model );
                const T* pValue = findRowValue<T>( row );
                if ( pValue == nullptr )
                    return true;
                if ( row._bReadOnly != SW_FALSE )
                {
                    if constexpr ( std::is_same_v<T, string> || std::is_same_v<T, hashed_string> )
                        drawReadOnlyText( row, pValue->c_str() );
                    else
                        drawReadOnlyText( row, row._valueText.c_str() );
                    return true;
                }
                drawTyped( row, model, *pValue );
                return true;
            }

        protected:
            /** @brief 고칠 수 있는 값 @p value 의 위젯을 그리고, 바뀌면 모델 명령으로 돌려줍니다. */
            virtual void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const T& value ) = 0;
        };

        // ------------------------------------------------------------------------------
        // 값 위젯. 프로퍼티와 CallInEditor 인자를 같은 함수로 그린다. 분기는 `PropertyGridWidgetFor<T>` 가 정한다
        // ------------------------------------------------------------------------------
        static_assert( ImGuiDataType_S8 + 1 == ImGuiDataType_U8 && ImGuiDataType_U8 + 1 == ImGuiDataType_S16 &&
                           ImGuiDataType_S16 + 2 == ImGuiDataType_S32 && ImGuiDataType_S32 + 2 == ImGuiDataType_S64 &&
                           ImGuiDataType_S64 + 1 == ImGuiDataType_U64,
                       "getNumberDataType assumes ImGuiDataType orders S8 U8 S16 U16 S32 U32 S64 U64" );

        /** @brief 숫자 타입에 대응하는 ImGui 데이터 타입입니다. 정수는 크기와 부호로 정합니다. */
        template <typename T>
        constexpr ImGuiDataType getNumberDataType()
        {
            if constexpr ( std::is_same_v<T, float32> )
            {
                return ImGuiDataType_Float;
            }
            else if constexpr ( std::is_same_v<T, float64> )
            {
                return ImGuiDataType_Double;
            }
            else
            {
                static_assert( std::is_integral_v<T> && sizeof( T ) <= 8, "Number widget needs an integer or float type" );
                constexpr int32 kSizeRank = sizeof( T ) == 1 ? 0 : ( sizeof( T ) == 2 ? 1 : ( sizeof( T ) == 4 ? 2 : 3 ) );
                return static_cast<ImGuiDataType>( ImGuiDataType_S8 + kSizeRank * 2 + ( std::is_unsigned_v<T> ? 1 : 0 ) );
            }
        }

        /** @brief 숫자 위젯의 서식입니다. 정수는 ImGui 의 타입별 서식(`%lld` 등)을 쓰고, 실수는 소수 둘째 자리까지 표시합니다. */
        template <typename T>
        const utf8* getNumberFormat()
        {
            if constexpr ( std::is_floating_point_v<T> )
                return "%.2f";
            else
                return ImGui::DataTypeGetInfo( getNumberDataType<T>() )->PrintFmt;
        }

        /** @brief Enter 로 확정하는 입력란입니다. 키 입력마다 인턴하지 않으려는 용도입니다. 확정했으면 true 입니다. */
        bool drawNameInput( EditorWidgets::WidgetID id, hashed_string& value, string& scratch )
        {
            scratch = value.c_str(); // 프레임마다 쓰는 칸은 저장 공간을 다시 쓰는 글을 넘긴다
            if ( EditorWidgets::inputText( id, scratch, ImGuiInputTextFlags_EnterReturnsTrue ) == false )
                return false;
            value = hashed_string( scratch.c_str() );
            return true;
        }

        // 아래 위젯 함수들은 `drawValueWidget` 의 값 종류별 분기를 한 함수씩 뺀 것이다(종류마다 읽고 되쓰는 규칙이 달라 한 함수에 두면 분기가 길어진다).

        /** @brief 행렬: 행 네 개를 한 그룹으로 둡니다. 되돌리기 추적이 마지막 항목(그룹)을 봅니다. */
        template <typename T>
        bool drawMatrixWidget( EditorWidgets::WidgetID id, T& value )
        {
            bool bChanged = false;
            {
                const ScopedEditorID idScope( id.c_str() );
                {
                    const ScopedEditorChrome groupScope = EditorChrome::beginGroup();
                    for ( int32 rowIndex = 0; rowIndex < 4; ++rowIndex )
                    {
                        const ScopedEditorID idScope2( rowIndex );
                        bChanged |= EditorWidgets::dragFloat4( SW_WIDGET_ID( "##row" ), value.data() + rowIndex * 4, EditorWidgets::kFineDragSpeed );
                    }
                }
            }
            return bChanged;
        }

        /** @brief 회전: 오일러 각(도)으로 편집하고 바뀐 프레임에만 쿼터니언으로 되씁니다. */
        template <typename T>
        bool drawRotationWidget( EditorWidgets::WidgetID id, T& value )
        {
            float3 degrees = value.getEulerAngles() * MathUtil::kRadianToDegree;
            if ( EditorWidgets::dragFloat3( id, degrees.data(), 0.5f, 0.0f, 0.0f, "%.1f deg" ) == false )
                return false;
            value = quaternion::makeFromYawPitchRoll( degrees * MathUtil::kDegreeToRadian );
            return true;
        }

        /** @brief 핸들(오브젝트 · 컴포넌트 · 슬롯): 핸들 종류마다 담긴 숫자를 그대로 입력란으로 보입니다. */
        template <typename T>
        bool drawHandleWidget( EditorWidgets::WidgetID id, T& value )
        {
            if constexpr ( std::is_same_v<T, GameObjectHandle> )
            {
                uint64 handleValue = value.value();
                if ( EditorWidgets::inputScalar( id, ImGuiDataType_U64, &handleValue ) == false )
                    return false;
                value = GameObjectHandle::fromValue( handleValue );
                return true;
            }
            else if constexpr ( std::is_same_v<T, ComponentHandle> )
            {
                uint64 arrID[2] = { value.objectID(), value.getComponentID() };
                if ( EditorWidgets::inputScalarN( id, ImGuiDataType_U64, arrID, 2 ) == false )
                    return false;
                value = ComponentHandle::makeOwned( arrID[0], arrID[1] );
                return true;
            }
            else
            {
                static_assert( std::is_same_v<T, SlotHandle>, "Handle widget: unknown handle type" );
                uint32 arrPart[2] = { value.index(), value.generation() };
                if ( EditorWidgets::inputScalarN( id, ImGuiDataType_U32, arrPart, 2 ) == false )
                    return false;
                value = SlotHandle::make( arrPart[0], arrPart[1] );
                return true;
            }
        }

        /**
         * @brief 압축 값: 성분 실수로 풀어 편집하고 `fromFloats` 로 다시 담습니다. 바뀐 프레임에만 다시 담으므로 편집하지 않은 값은 비트가 그대로입니다.
         * @details 범위(`kRangeMin` · `kRangeMax`)로 제한하므로 위젯이 `fromFloats` 의 자르기 · 무한대에 닿지 않는다.
         */
        template <typename T>
        bool drawPackedWidget( EditorWidgets::WidgetID id, T& value )
        {
            using Traits        = PackedValueTraits<T>;
            PackedFloats floats = Traits::toFloats( value );
            if ( EditorWidgets::dragScalarN( id, ImGuiDataType_Float, floats._arrValue, static_cast<int32>( Traits::kComponentCount ), Traits::kDragSpeed, &Traits::kRangeMin,
                                             &Traits::kRangeMax, "%.4f" ) == false )
                return false;
            value = Traits::fromFloats( floats );
            return true;
        }

        /** @brief 방향: 저장된 좌표 (u, v) 가 아니라 방향으로 편집합니다. 영벡터를 만들면 +z 로 갑니다(`OctahedralNormal::fromNormal`). */
        template <typename T>
        bool drawDirectionWidget( EditorWidgets::WidgetID id, T& value )
        {
            float3 direction = value.toNormal();
            if ( EditorWidgets::dragFloat3( id, direction.data(), EditorWidgets::kFineDragSpeed ) == false )
                return false;
            value = OctahedralNormal::fromNormal( direction );
            return true;
        }

        /** @brief 시각: 틱 수 정수로 드래그합니다. 단위는 형식이 든다(`UnixMilliseconds` 면 밀리초). */
        template <typename T>
        bool drawTimePointWidget( EditorWidgets::WidgetID id, T& value )
        {
            int64 count = value.count();
            if ( EditorWidgets::dragScalar( id, getNumberDataType<int64>(), &count, 1.0f, nullptr, nullptr, getNumberFormat<int64>() ) == false )
                return false;
            value = T{ count };
            return true;
        }

        /**
         * @brief 태그는 여기서 고치지 않고 이름만 보인다. 속성 칸은 `DeclaredNamePropertyDrawer`, CallInEditor 인자는 `drawMethodArgumentSlot` 이 선언 표 콤보(`DeclaredNameCombo`)로 고른다.
         * @details 글로 치는 길을 두면 표에 없는 이름을 넣어 볼 수 있다. 콤보는 상태(목록 · 검색 글)가 있어 상태 없는 이 위젯 표에 두지 않는다.
         */
        template <typename T>
        bool drawTagWidget( EditorWidgets::WidgetID /*id*/, T& value )
        {
            ImGui::TextUnformatted( value.isValid() ? value.getString() : SW_LOCKEY( "EdCommon", "NoneChoice" ) );
            return false;
        }

        /**
         * @brief 내장 값 하나를 편집하는 위젯입니다. 메타데이터(범위, 단위, 색, 애셋 경로)를 모르는 기본 형태입니다.
         * @details CallInEditor 인자 입력란은 항상 이 위젯을 쓰고, 메타데이터가 필요 없는 분기(행렬, 회전, 핸들, 태그)의 프로퍼티도
         *          이 위젯을 쓴다. 분기가 늘었는데 여기에 분기가 없으면 컴파일되지 않는다.
         * @return 값이 바뀌었으면 true 입니다.
         */
        template <typename T>
        bool drawValueWidget( EditorWidgets::WidgetID id, T& value )
        {
            constexpr PropertyGridValueWidget kWidget = PropertyGridWidgetFor<T>::kWidget;
            if constexpr ( kWidget == PropertyGridValueWidget::Number )
            {
                return EditorWidgets::dragScalar( id, getNumberDataType<T>(), &value, std::is_integral_v<T> ? 1.0f : EditorWidgets::kFineDragSpeed, nullptr, nullptr, getNumberFormat<T>() );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Checkbox )
            {
                if constexpr ( std::is_same_v<T, bool> )
                {
                    return EditorWidgets::drawToggle( { EditorToggleType::Checkbox, id.c_str(), &value } );
                }
                else
                {
                    bool bValue = value.load( std::memory_order_relaxed );
                    if ( EditorWidgets::drawToggle( { EditorToggleType::Checkbox, id.c_str(), &bValue } ) == false )
                        return false;
                    value.store( bValue, std::memory_order_relaxed );
                    return true;
                }
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Text )
            {
                return EditorWidgets::drawTextField( id.c_str(), value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Name )
            {
                string scratch;
                return drawNameInput( id, value, scratch ); // 메서드 인자 칸이라 드물다 — 저장 공간을 이어 쓰지 않는다
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Vector2 )
            {
                return EditorWidgets::dragFloat2( id, value.data(), EditorWidgets::kDefaultDragSpeed );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Vector3 )
            {
                return EditorWidgets::dragFloat3( id, value.data(), EditorWidgets::kDefaultDragSpeed );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Vector4 )
            {
                return EditorWidgets::dragFloat4( id, value.data(), EditorWidgets::kFineDragSpeed );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Matrix )
            {
                return drawMatrixWidget( id, value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Rotation )
            {
                return drawRotationWidget( id, value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Handle )
            {
                return drawHandleWidget( id, value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Packed )
            {
                return drawPackedWidget( id, value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Direction )
            {
                return drawDirectionWidget( id, value );
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::Duration )
            {
                return EditorWidgets::dragDuration( id, value ); // 인자는 초로 드래그한다. 프로퍼티는 칸 단위로 그린다(`DurationProperty`)
            }
            else if constexpr ( kWidget == PropertyGridValueWidget::TimePoint )
            {
                return drawTimePointWidget( id, value );
            }
            else
            {
                static_assert( kWidget == PropertyGridValueWidget::Tag, "drawValueWidget: no widget for this PropertyGridValueWidget" );
                return drawTagWidget( id, value );
            }
        }

        /** @brief CallInEditor 인자 입력란 하나를 그 C++ 타입의 위젯으로 그립니다. `PropertyGridBuiltinValue` 테이블의 항목마다 하나씩 있습니다. */
        template <typename T>
        bool drawMethodArgument( EditorWidgets::WidgetID id, TaskValue& value )
        {
            T edited = value.getValue<T>();
            if ( drawValueWidget( id, edited ) == false )
                return false;
            value = TaskValue{ std::move( edited ) };
            return true;
        }

        using DrawMethodArgumentFunction = bool ( * )( EditorWidgets::WidgetID id, TaskValue& value );

        template <typename TTypeList>
        struct DrawMethodArgumentTable;

        /** @brief 인자 위젯 테이블입니다. 순서는 `PropertyGridBuiltinValue` 테이블과 같습니다(내장 줄, 이어서 형식 목록의 줄). */
        template <typename... TValue>
        struct DrawMethodArgumentTable<PropertyGridTypeList<TValue...>>
        {
            static constexpr DrawMethodArgumentFunction kArrDraw[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, ... ) &drawMethodArgument<CppType>,
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                &drawMethodArgument<TValue>... };
        };

        using MethodArgumentTable = DrawMethodArgumentTable<PropertyGridValueTypes>;

        // ------------------------------------------------------------------------------
        // 숫자 프로퍼티. 정수 여덟 개와 실수 두 개가 같은 경로로 그리고, 타입마다 다른 것은 ImGui 데이터 타입뿐이다
        // 위젯은 값 행의 사본을 고치고, 바뀌면 실수는 저장 단위 값을 `setRowNumber` 로(허용 범위 자르기는 모델이 한다), 정수는 범위로 자른 값을 `setRowValue` 로 돌려준다
        // ------------------------------------------------------------------------------
        template <typename T>
        class NumericProperty : public TypedProperty<T>
        {
            static constexpr bool kIsInteger = std::is_integral_v<T>;

        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const T& value ) override
            {
                // 표시 단위(라디안에서 도)의 배율은 실수에만 적용한다. 정수는 단위를 문자열로만 붙인다. 단위 · 서식은 모델이 묶음과 함께 캐시한다.
                const float64 scale     = kIsInteger ? 1.0 : static_cast<float64>( row._scale );
                const float32 dragSpeed = kIsInteger ? 1.0f : ( row._dragSpeed > 0.0f ? row._dragSpeed : EditorWidgets::kFineDragSpeed );
                // 위젯은 `UIMin` 과 `UIMax`(없으면 `Min` 과 `Max`) 안에서 움직인다. 적히지 않은 쪽은 nullptr 이므로 ImGui 가 타입의 범위로 제한한다(uint8 은 0..255).
                const PropertyGridNumericRange& range    = row._range;
                const T                         minValue = static_cast<T>( range._widgetMin * scale );
                const T                         maxValue = static_cast<T>( range._widgetMax * scale );
                const T*                        pMin     = range._bHasWidgetMin ? &minValue : nullptr;
                const T*                        pMax     = range._bHasWidgetMax ? &maxValue : nullptr;
                const utf8* const               pFormat  = model.getOrCreateUnitNumberFormat( row._rowID, getNumberFormat<T>() );

                T    widgetValue = kIsInteger ? value : static_cast<T>( static_cast<float64>( value ) * scale );
                bool bChanged    = false;
                if ( range._bSlider )
                    bChanged = EditorWidgets::sliderScalar( kValueWidgetID, getNumberDataType<T>(), &widgetValue, pMin, pMax, pFormat );
                else
                    bChanged = EditorWidgets::dragScalar( kValueWidgetID, getNumberDataType<T>(), &widgetValue, dragSpeed, pMin, pMax, pFormat );
                this->showTooltipIfHovered( row );
                if ( bChanged == false )
                    return;
                // 정수는 값 그대로 쓴다 — 수 명령(float64)을 거치면 2^53 을 넘는 int64 · uint64 의 아래 비트가 깎인다.
                if constexpr ( kIsInteger )
                    model.setRowValue( row._rowID, TaskValue{ PropertyGridLayout::clampIntegerToAllowedRange( range, widgetValue ) } );
                else
                    model.setRowNumber( row._rowID, static_cast<float64>( widgetValue ) / scale );
            }
        };

        /**
         * @brief 시간 길이 칸입니다. 칸 단위(…Ms 면 밀리초)로 센 수를 드래그하고, 범위가 있으면 같은 단위로 슬라이더를 그린다(언리얼 `ForceUnits` 칸과 같은 자리).
         * @details 배율(`row._scale`)은 모델이 칸 단위로 정했다. 바뀐 수는 그 단위 그대로 모델 명령(`setRowNumber`)으로 돌려주고 나노초로 바꾸는 일은 칸이 한다(`PropertyInfo::writeNumber`).
         */
        class DurationProperty : public TypedProperty<Duration>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const Duration& value ) override
            {
                constexpr float32               kDragSpeed = 0.1f;
                const PropertyGridNumericRange& range      = row._range;
                const float64                   minValue   = range._widgetMin;
                const float64                   maxValue   = range._widgetMax;
                const float64*                  pMin       = range._bHasWidgetMin ? &minValue : nullptr;
                const float64*                  pMax       = range._bHasWidgetMax ? &maxValue : nullptr;
                const utf8* const               pFormat    = model.getOrCreateUnitNumberFormat( row._rowID, getNumberFormat<float64>() );

                float64 shown    = static_cast<float64>( value.toNanoseconds() ) * static_cast<float64>( row._scale );
                bool    bChanged = false;
                if ( range._bSlider )
                    bChanged = EditorWidgets::sliderScalar( kValueWidgetID, ImGuiDataType_Double, &shown, pMin, pMax, pFormat );
                else
                    bChanged = EditorWidgets::dragScalar( kValueWidgetID, ImGuiDataType_Double, &shown, kDragSpeed, pMin, pMax, pFormat );
                showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowNumber( row._rowID, shown );
            }
        };

        // ------------------------------------------------------------------------------
        // 그 밖의 내장 타입 — 사본을 고쳐 바뀌면 `setRowValue` 로 돌려준다
        // ------------------------------------------------------------------------------
        /**
         * @brief 메타데이터가 필요 없는 분기(bool 체크박스, float2, 행렬, 회전, 핸들, 태그, 압축 값, 방향)의 프로퍼티입니다. 편집 위젯은 인자 입력란과 같습니다.
         * @details reflected_atomic<bool> 을 되돌리기에서 빼는 일은 모델이 한다(`PropertyGridViewModel::ensureEditSpan`).
         */
        template <typename T>
        class ValueProperty : public TypedProperty<T>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const T& value ) override
            {
                T          edited   = value;
                const bool bChanged = drawValueWidget( kValueWidgetID, edited );
                this->showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ std::move( edited ) } );
            }
        };

        /**
         * @brief 컴포넌트 핸들의 위젯입니다. 대상 타입이 있는 핸들(`TComponentHandle<T>`)은 선택기만 그리고, 없는 핸들은 `ValueProperty` 와 같이 그립니다.
         * @details 선택기가 쓰는 값은 열거한 컴포넌트의 `getHandle()` 뿐이라 타입이 틀린 값이 들어갈 수 없다(모델의 `collectComponentChoices`).
         *          대상 타입이나 편집 대상의 씬이 없으면 모델이 오류 글을 채우고 한 번 로그를 남긴다 — 선택기를 그리지 않는다. 활성 씬이나 모든 컴포넌트로 넓히는 것은 폴백이다.
         */
        class ComponentHandleProperty : public ValueProperty<ComponentHandle>
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                if ( row._bHandlePicker == SW_FALSE || row._bHandleUnavailable == SW_FALSE )
                    return ValueProperty::draw( row, model );
                EditorThemeUtil::textError( row._valueText.c_str() );
                showTooltipIfHovered( row );
                return true;
            }

        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const ComponentHandle& value ) override
            {
                if ( row._bHandlePicker == SW_FALSE )
                {
                    ValueProperty::drawTyped( row, model, value );
                    return;
                }
                ComponentHandle picked{};
                // 고른 것은 모델 명령 한 번(통지 · 되돌리기)이다. Selectable 은 위젯의 활성 ~ 해제가 아니라 되돌리기 추적을 부르지 않는다.
                const bool bPicked = drawPicker( _pLabel, row._valueText, row._handleState, value, model, row._handleTargetTypeName, _listChoice, picked );
                if ( bPicked || acceptComponentDrop( row, model, value, picked ) )
                {
                    // `picked` 는 값 자체라 값 주소 쪽 변환(`formatValueText`)으로 쓴다. 객체 주소 쪽(`formatPropertyText`)은 오프셋을 한 번 더 더한다.
                    const string undoLabel = PropertyGridLayout::makeUndoLabel( row._label.c_str() );
                    model.setPropertyText( row._rowID, ValueSerializer::formatValueText( ValueAddress{ &picked }, row._typeName, SerializeContext::getDefault( SerializePurpose::Authoring ) ),
                                           undoLabel.c_str() );
                }
                showTooltipIfHovered( row );
            }

        public:
            /**
             * @brief 계층 행(`GameObject` 페이로드)을 칸에 놓았으면 그 오브젝트의 첫 대상 타입 컴포넌트 핸들을 @p outPicked 에 담고 true 입니다(언리얼 액터 칸 · 유니티 컴포넌트 칸).
             * @details 대상 타입 컴포넌트가 없는 오브젝트는 놓을 자리를 열지 않는다(R11). 지금 값과 같으면 false 입니다. 직전 항목(선택기 콤보)이 놓을 자리다.
             */
            static bool acceptComponentDrop( const PropertyValueRow& row, const PropertyGridViewModel& model, ComponentHandle current, ComponentHandle& outPicked )
            {
                const EditorPayloadTypeSet types{ EditorPayloadType::GameObject };
                EditorDragPayload          dragged{};
                ComponentHandle            handle{};
                EditorInputGUI::DropResult drop{};
                const bool                 bDropped = EditorInputGUI::peekPayload( types, dragged ) && model.tryGetObjectComponent( row._handleTargetTypeName, dragged._id, handle ) && EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ types }, drop );
                if ( bDropped == false )
                    return false;
                if ( handle == current )
                    return false;
                outPicked = handle;
                return true;
            }

            /**
             * @brief 선택기 콤보 하나입니다. 프로퍼티와 CallInEditor 인자(`PropertyDrawerSubsystem::drawMethodArgumentSlot`)가 같은 것을 씁니다.
             * @details 고를 수 있는 값은 "(none)" 과 @p targetTypeName 의 열거한 컴포넌트 핸들뿐이다. 목록은 콤보가 열리는 프레임에만 @p inoutListChoice 에 모은다.
             * @return 지금 값과 다른 것을 골랐으면 true 이고 @p outPicked 에 담습니다.
             */
            static bool drawPicker( const utf8* pLabel, const string& preview, PropertyGridHandleState state, ComponentHandle current, const PropertyGridViewModel& model,
                                    const hashed_string& targetTypeName, vector<PropertyGridComponentChoice>& inoutListChoice, ComponentHandle& outPicked )
            {
                const bool                      bColored  = state == PropertyGridHandleState::Missing || state == PropertyGridHandleState::WrongType;
                const Color&                    warnColor = state == PropertyGridHandleState::Missing ? SW_THEME_COLOR( "Signal", "Warning" ) : SW_THEME_COLOR( "Signal", "Error" );
                const EditorWidgets::ScopedMenu combo     = EditorWidgets::beginCombo( pLabel, preview.c_str(), 0, bColored ? &warnColor : nullptr );
                if ( combo.isOpen() == false )
                    return false;
                // 콤보가 열리는 프레임에만 모은다(씬의 컴포넌트를 모두 훑는다). 열린 동안 프레임마다 다시 모으지 않는다.
                if ( ImGui::IsWindowAppearing() )
                    model.collectComponentChoices( targetTypeName, inoutListChoice );
                ComponentHandle picked{};
                bool            bPicked = false;
                if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdCommon", "NoneChoice" ), current.isValid() == false } ) )
                    bPicked = true;
                EditorAutomationTags::record( "inspector.handle.none" ); // 시나리오가 누른다 — 콤보를 연 프레임에만 그려진다
                if ( inoutListChoice.empty() )
                    ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "NoneInScene", TextArgumentList().addText( "type", targetTypeName.c_str() ) ).c_str() );
                EditorVirtualList virtualList( static_cast<int32>( inoutListChoice.size() ) );
                while ( virtualList.step() )
                {
                    for ( int32 index = virtualList.getBegin(); index < virtualList.getEnd(); ++index )
                    {
                        const PropertyGridComponentChoice& choice = inoutListChoice[static_cast<size_t>( index )];
                        if ( EditorWidgets::drawSelectable( { choice._label.c_str(), choice._handle == current } ) )
                        {
                            picked  = choice._handle;
                            bPicked = true;
                        }
                        EditorAutomationTags::recordFormat( "inspector.handle.choice.%#", choice._label );
                    }
                }
                if ( bPicked == false || picked == current ) // 값만 고른다 — 콤보는 돌아갈 때 닫힌다
                    return false;
                outPicked = picked;
                return true;
            }

        private:
            vector<PropertyGridComponentChoice> _listChoice; ///< 콤보가 열리는 프레임에만 채운다
        };

        class StringProperty : public TypedProperty<string>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const string& value ) override
            {
                _edited             = value; // 보이는 행마다 프레임마다 오므로 저장 공간을 다시 쓴다(고쳤을 때만 아래서 넘긴다)
                const bool bChanged = row._bMultiline != SW_FALSE ? EditorWidgets::drawTextFieldMultiline( _pLabel, _edited ) : EditorWidgets::drawTextField( _pLabel, _edited );
                showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ std::move( _edited ) } );
            }

        private:
            string _edited{}; ///< 글 칸이 고치는 사본(행 사이에 저장 공간을 이어 쓴다)
        };

        class HashedStringProperty : public TypedProperty<hashed_string>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const hashed_string& value ) override
            {
                hashed_string edited         = value;
                bool          bChanged       = false;
                bool          bUnknownSource = row._nameSource.empty();
                if ( bUnknownSource == false )
                    bChanged = drawNameChoice( kValueWidgetID, row._nameSource, edited, bUnknownSource );
                if ( bUnknownSource )
                    bChanged = drawNameInput( kValueWidgetID, edited, _textScratch );
                showTooltipIfHovered( row );
                // 되돌리기는 프로퍼티 값(이름의 글자)으로 남는다 — 인턴된 문자열은 해제되지 않으므로 되돌린 이름도 언제나 다시 인턴된다.
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ edited } );
            }

        private:
            /**
             * @brief 이름 칸을 출처(`PROPERTY( NameSource = … )`, `PropertyNameSource`)의 이름 목록에서 고르는 콤보로 그립니다. 고쳤으면 true 입니다.
             * @details 지금 값이 목록에 없으면(지운 프로필 · 오타) 맨 끝 항목으로 남겨 보인다 — 조용히 첫 이름으로 바꾸지 않는다(검증이 오류를 낸다).
             *          모르는 출처면 @p outbUnknownSource 를 세우고 그리지 않는다(부르는 쪽이 글 칸을 그린다).
             */
            bool drawNameChoice( EditorWidgets::WidgetID id, const hashed_string& source, hashed_string& value, bool& outbUnknownSource )
            {
                outbUnknownSource = NamedEntryRegistry<PropertyNameSource>::find( source.view() ) == nullptr;
                if ( outbUnknownSource )
                {
                    // 모르는 출처 오류를 남긴다(로그 한 번). 위젯 하나가 모든 행을 그리므로 `_listName`(다른 행의 열린 콤보 목록)은 넘기지 않는다
                    vector<hashed_string> listUnused;
                    (void)PropertyGridViewModel::collectNameChoices( source, value, listUnused );
                    return false;
                }
                // 닫힌 칸은 지금 값만 그린다. 이름 목록은 콤보가 열리는 프레임에만 모은다(`drawPicker` 와 같다).
                const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( id.c_str(), value.c_str() );
                if ( combo.isOpen() == false )
                    return false;
                if ( ImGui::IsWindowAppearing() )
                    (void)PropertyGridViewModel::collectNameChoices( source, value, _listName );
                bool              bPicked = false;
                EditorVirtualList virtualList( static_cast<int32>( _listName.size() ) );
                while ( virtualList.step() )
                {
                    for ( int32 index = virtualList.getBegin(); index < virtualList.getEnd(); ++index )
                    {
                        const hashed_string& name = _listName[static_cast<size_t>( index )];
                        const ScopedEditorID idScope( index ); // 이름이 겹쳐도 항목마다 id 가 갈린다
                        if ( EditorWidgets::drawSelectable( { name.c_str(), name == value } ) && name != value )
                        {
                            value   = name;
                            bPicked = true;
                        }
                    }
                }
                return bPicked;
            }

        private:
            vector<hashed_string> _listName{};    ///< `drawNameChoice` 가 콤보를 여는 프레임에 채우는 이름 목록
            string                _textScratch{}; ///< `drawNameInput` 의 글 칸
        };

        /**
         * @brief `AssetRef<T>` · `DataPath` 칸입니다 — 글로 치거나 끌어 놓거나 받는 종류로 거른 선택 팝업에서 고릅니다(언리얼 FSoftObjectPath 칸).
         * @details 값은 칸을 떠날 때 모델에 글로 넣어(`setPropertyText`) 되돌리기에 남고 종류 검사를 지난다. 값 행의 값 글(`_valueText`)이 경로다.
         *          받는 종류는 `AssetRef<T>` 면 대상 종류, `DataPath` 면 `FileFilter` 다(모델의 `canAcceptAssetPath`). 글을 치는 칸은 한 번에 하나라 버퍼도 하나다.
         */
        class AssetRefProperty : public BuiltinPropertyBase
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                if ( row._bReadOnly != SW_FALSE )
                {
                    drawReadOnlyText( row, row._valueText.c_str() );
                    return true;
                }
                string                 droppedPath;
                bool                   bEdited = false;
                const AssetFieldAction action  = drawAssetPathField(
                    [this, &row, &bEdited]( const utf8* pID )
                {
                    if ( ImGui::GetActiveID() != ImGui::GetID( pID ) )
                        _buffer = row._valueText;
                    // 칸 id 는 @p pID 그대로다 — 위의 활성 비교와 같은 id 라야 치는 동안 버퍼를 값으로 덮지 않는다.
                    bEdited = EditorWidgets::drawHintField( pID, _buffer, SW_LOCKEY( "EdCommon", "DataPathHint" ), nullptr )._bDeactivatedAfterEdit;
                },
                    row, model, string_view{ row._valueText }, droppedPath );
                const bool bTextEdited = bEdited && _buffer != row._valueText;
                if ( applyAssetFieldAction( action, row, model, droppedPath ) == false && bTextEdited )
                    model.setPropertyText( row._rowID, _buffer, "Edit Path" );
                showTooltipIfHovered( row );
                return true;
            }

        private:
            string _buffer;
        };

        /**
         * @brief `CatalogKey<Tag>` 칸입니다 — 참조 표가 정한 카탈로그의 항목 id 를 콤보에서 고르거나 글로 칩니다(언리얼 `FDataTableRowHandle` 의 행 고르기).
         * @details 항목은 콤보를 연 프레임에 한 번 워커 읽기를 걸어 받는다(리소스를 읽는다 — 열려 있는 동안 다시 읽지 않는다). 위젯 하나가 그 종류의 행을 모두 그리므로 연 행을 기억한다.
         *          값은 모델에 글로 넣어(`setPropertyText`) 되돌리기에 남는다. 목록에 없는 id 도 칠 수 있다 — 대조는 쿠커와 쓰는 쪽의 형식 있는 조회가 한다.
         */
        class CatalogKeyProperty : public BuiltinPropertyBase
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                if ( row._bReadOnly != SW_FALSE )
                {
                    drawReadOnlyText( row, row._valueText.c_str() );
                    return true;
                }
                {
                    const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( _pLabel, row._valueText.empty() ? SW_LOCKEY( "EdCommon", "NoneChoice" ) : row._valueText.c_str() );
                    if ( combo.isOpen() == false && _openRowID == row._rowID )
                        _openRowID = constant::InvalidIndex::kUint32;
                    if ( combo.isOpen() )
                    {
                        const string undoLabel = PropertyGridLayout::makeUndoLabel( row._label.c_str() ); // 콤보가 열린 동안만 쓴다(닫힌 행마다 프레임마다 짓지 않는다)
                        if ( _openRowID != row._rowID )
                        {
                            _openRowID = row._rowID;
                            _listID.clear();
                            _bListed  = model.requestCatalogKeyEntries( row._rowID );
                            _bReading = _bListed;
                        }
                        if ( _bReading && model.takeCatalogKeyEntries( _listID ) )
                            _bReading = false;
                        if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdCommon", "NoneChoice" ), row._valueText.empty() } ) && row._valueText.empty() == false )
                            model.setPropertyText( row._rowID, string{}, undoLabel.c_str() );
                        if ( _bListed == false )
                            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EditorInspector", "NoCatalogRow", TextArgumentList().addText( "table", "CatalogKeyTable.gen.h" ) ).c_str() );
                        if ( _bReading )
                            ImGui::TextDisabled( "%s", SW_LOCKEY( "EditorCatalog", "Scanning" ) );
                        EditorVirtualList virtualList( static_cast<int32>( _listID.size() ) );
                        while ( virtualList.step() )
                        {
                            for ( int32 index = virtualList.getBegin(); index < virtualList.getEnd(); ++index )
                            {
                                const string& id = _listID[static_cast<size_t>( index )];
                                if ( EditorWidgets::drawSelectable( { id.c_str(), id == row._valueText } ) && id != row._valueText )
                                    model.setPropertyText( row._rowID, id, undoLabel.c_str() );
                                EditorAutomationTags::recordFormat( "inspector.catalogkey.choice.%#", id );
                            }
                        }
                    }
                }
                showTooltipIfHovered( row );
                return true;
            }

        private:
            vector<string> _listID{};                                     ///< 연 콤보의 항목 id(이름순)
            uint32         _openRowID{ constant::InvalidIndex::kUint32 }; ///< 콤보가 열린 행 — 바뀌면 다시 모은다
            bool           _bListed{ false };                             ///< 표에 그 종류의 줄이 있었다
            bool           _bReading{ false };                            ///< 워커 읽기의 결과를 기다린다
        };

        class Float3Property : public TypedProperty<float3>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const float3& value ) override
            {
                // 라디안으로 저장한 각도(`Units=rad`)는 도로 보여 주고 편집한다. 바뀌었을 때만 다시 쓴다.
                float3 edited      = value;
                uint32 changedAxes = 0; // 색 선택기는 0 — 색은 통째로 쓴다
                bool   bChanged    = false;
                if ( row._bColor != SW_FALSE )
                {
                    bChanged = EditorWidgets::colorEdit3( kValueWidgetID, edited.data(), getColorFlags( row ) );
                }
                else if ( row._scale != 1.0f )
                {
                    float3 shown = edited * row._scale;
                    changedAxes  = EditorWidgets::drawVector3Control( _pLabel, shown, 0.0f, EditorWidth::columns( EditorWidgets::kVectorLabelColumns ), row._dragSpeed );
                    if ( changedAxes != 0 )
                        edited = shown * ( 1.0f / row._scale ); // 고치지 않은 축의 왕복 오차는 `changedAxes` 가 걸러 쓰지 않는다
                }
                else
                {
                    changedAxes = EditorWidgets::drawVector3Control( _pLabel, edited );
                }
                showTooltipIfHovered( row );
                if ( bChanged || changedAxes != 0 )
                    model.setRowValue( row._rowID, TaskValue{ edited }, changedAxes );
            }
        };

        class Float4Property : public TypedProperty<float4>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const float4& value ) override
            {
                float4     edited   = value;
                const bool bChanged = row._bColor != SW_FALSE ? EditorWidgets::colorEdit4( kValueWidgetID, edited.data(), getColorFlags( row ) ) : EditorWidgets::dragFloat4( kValueWidgetID, edited.data(), EditorWidgets::kFineDragSpeed );
                showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ edited } );
            }
        };

        /** @brief 적는 색(`SRGBColor`)은 형식만 보고 색 선택기로 그린다. ImGui 색 선택기는 감마 공간이라 적은 sRGB 값을 그대로 편집한다. */
        class SRGBColorProperty : public TypedProperty<SRGBColor>
        {
        protected:
            void drawTyped( const PropertyValueRow& row, PropertyGridViewModel& model, const SRGBColor& value ) override
            {
                SRGBColor  edited   = value;
                const bool bChanged = EditorWidgets::colorEdit4( kValueWidgetID, &edited._r, ImGuiColorEditFlags_Float );
                showTooltipIfHovered( row );
                if ( bChanged )
                    model.setRowValue( row._rowID, TaskValue{ edited } );
            }
        };

        /**
         * @brief 내장 타입 하나의 프로퍼티 위젯을 만듭니다. 분기는 `PropertyGridWidgetFor<T>` 가 정합니다.
         * @details 메타데이터(범위, 단위, 색, 애셋 경로)를 읽는 분기는 전용 클래스를 쓰고, 나머지는 `ValueProperty` 를 씁니다.
         */
        template <typename T>
        unique_ptr<IPropertyDrawer> createBuiltinProperty()
        {
            constexpr PropertyGridValueWidget kWidget = PropertyGridWidgetFor<T>::kWidget;
            if constexpr ( std::is_same_v<T, ComponentHandle> )
                return make_unique<ComponentHandleProperty>();
            else if constexpr ( std::is_same_v<T, SRGBColor> )
                return make_unique<SRGBColorProperty>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Duration )
                return make_unique<DurationProperty>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Number )
                return make_unique<NumericProperty<T>>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Text )
                return make_unique<StringProperty>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Name )
                return make_unique<HashedStringProperty>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Vector3 )
                return make_unique<Float3Property>();
            else if constexpr ( kWidget == PropertyGridValueWidget::Vector4 )
                return make_unique<Float4Property>();
            else
                return make_unique<ValueProperty<T>>();
        }

        constexpr const utf8* kRegistryLabel = "Inspector property type"; ///< 등록 거절 로그에 나오는 이름

        /** @brief 엔진 값 형식(`PropertyGridValueTypes`)의 위젯을 테이블의 이름으로 등록합니다. */
        template <typename TRegistry, typename... TValue>
        void registerValueTypeProperties( TRegistry& registry, PropertyGridTypeList<TValue...> )
        {
            uint32 index = PropertyGridBuiltinValue::kBuiltinCount;
            ( (void)registry.addOwnedLogged( createBuiltinProperty<TValue>(), kRegistryLabel, PropertyGridBuiltinValue::getBuiltin( index++ )._pTypeName ), ... );
        }

    } // namespace

    PropertyDrawerSubsystem::PropertyDrawerSubsystem()
        : _registry{ RegistrationOrder::Insertion, TextCase::IgnoreCase }
        , _listDrawerSubscription{}
        , _syncedGeneration{ constant::InvalidIndex::kUint32 }
    {
    }

    PropertyDrawerSubsystem::~PropertyDrawerSubsystem() = default;

    IPropertyDrawer* PropertyDrawerSubsystem::find( string_view typeName ) const
    {
        return _registry.findByName( typeName );
    }

    void PropertyDrawerSubsystem::registerDefaults()
    {
        _listDrawerSubscription.clear();
        _registry.clear();
        registerBuiltins();
        _syncedGeneration = constant::InvalidIndex::kUint32;
        syncWithRegistry();
    }

    void PropertyDrawerSubsystem::syncWithRegistry()
    {
        using DrawerRegistry                        = NamedEntryRegistry<EditorPropertyDrawerRegistration>;
        const EditorExtensionRegistrationList& list = DrawerRegistry::getList();
        if ( list.getGeneration() == _syncedGeneration )
            return;
        _syncedGeneration = list.getGeneration();
        // 앞 세대의 확장을 거두면 가렸던 내장 위젯이 돌아온다(`RegistrationList::addOverride`). 그다음 지금 항목을 모두 건다.
        _listDrawerSubscription.clear();
        for ( uint32 index = 0; index < DrawerRegistry::getCount(); ++index )
        {
            const EditorPropertyDrawerRegistration& registration = DrawerRegistry::getAt( index );
            _listDrawerSubscription.push_back( _registry.addOverride( registration._pCreate(), kRegistryLabel, registration._pID ) );
        }
    }

    void PropertyDrawerSubsystem::registerBuiltins()
    {
        // 빈 표의 내장 이름들이다 — 겹치면 레지스트리가 오류로 알린다.
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, ... ) (void)_registry.addOwnedLogged( createBuiltinProperty<CppType>(), kRegistryLabel, #CanonicalName );
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
        registerValueTypeProperties( _registry, PropertyGridValueTypes{} );
        (void)_registry.addOwnedLogged( make_unique<AssetRefProperty>(), kRegistryLabel, AssetRefBase::kTypeName );
        (void)_registry.addOwnedLogged( make_unique<AssetRefProperty>(), kRegistryLabel, DataPath::kTypeName ); // 종류를 가르지 않는 에셋 경로다 — 같은 칸을 쓴다
        (void)_registry.addOwnedLogged( make_unique<CatalogKeyProperty>(), kRegistryLabel, CatalogKeyBase::kTypeName );
    }

    bool PropertyDrawerSubsystem::drawMethodArgumentSlot( const utf8* pLabel, PropertyGridMethodArgumentSlot& slot, const FunctionParameterInfo& parameter, const PropertyGridViewModel& model,
                                                          vector<PropertyGridComponentChoice>& inoutListChoice, DeclaredNameCombo<TagID>& inoutTagCombo )
    {
        if ( slot._value.hasValue() == false || slot._builtinIndex >= SW_COUNT_OF( MethodArgumentTable::kArrDraw ) )
        {
            ImGui::TextDisabled( "%s", SW_LOCKEYFORMAT( "EdFormat", "UnsupportedInUI", TextArgumentList().addText( "label", pLabel ) ).c_str() );
            return false;
        }
        if ( PropertyGridBuiltinValue::getBuiltin( slot._builtinIndex )._widget == PropertyGridValueWidget::Tag )
        {
            EditorWidgets::drawPropertyRowLabel( pLabel );
            const TagID current = slot._value.getValue<TagID>();
            TagID       picked{};
            if ( inoutTagCombo.draw( "##arg", current.isValid() ? string_view( current.getString() ) : string_view{}, picked ) == false )
                return false;
            slot._value = TaskValue{ picked };
            return true;
        }
        if ( parameter._handleTargetTypeName.empty() )
        {
            EditorWidgets::drawPropertyRowLabel( pLabel ); // 인자 이름은 칸 앞에 — 칸에 보이는 이름표를 주면 오른쪽에 붙는다
            return MethodArgumentTable::kArrDraw[slot._builtinIndex]( SW_WIDGET_ID( "##arg" ), slot._value );
        }

        // 타입 핸들 인자 — 프로퍼티와 같은 선택기다. 칸의 값은 타입 없는 핸들이고(`_typeName` 이 `ComponentHandle`), 호출 썽크가 대상 타입을 다시 확인한다.
        const ComponentHandle*         pCurrent = slot._value.getStoredSize() == sizeof( ComponentHandle ) ? slot._value.getPointer<ComponentHandle>() : nullptr;
        PropertyGridHandleState        state{};
        const expected<string, string> preview = pCurrent != nullptr ? model.describeComponentHandle( parameter._handleTargetTypeName, *pCurrent, state )
                                                                     : expected<string, string>( unexpected<string>( "(unsupported argument value)" ) );
        if ( pCurrent == nullptr || preview.has_value() == false )
        {
            ImGui::TextDisabled( "%s", pLabel );
            ImGui::SameLine();
            EditorThemeUtil::textError( preview.error().c_str() );
            return false;
        }
        ComponentHandle picked{};
        if ( ComponentHandleProperty::drawPicker( pLabel, *preview, state, *pCurrent, model, parameter._handleTargetTypeName, inoutListChoice, picked ) == false )
            return false;
        slot._value = TaskValue{ picked };
        return true;
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorPropertyDrawerRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )

    SW_EDITOR_SUBSYSTEM( PropertyDrawerSubsystem );
} // namespace sw::editor

#include "PropertyDrawerSubsystem.cpp.gen.inl"
