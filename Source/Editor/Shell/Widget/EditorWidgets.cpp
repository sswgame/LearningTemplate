// ImGui 입력 위젯 · 단추를 직접 부르는 유일한 자리다(린트 `code-patterns`(imgui_calls)).
#include "pch.h"

#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Duration.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Localization/EditorDataLocalization.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Base/Workspace/View/GizmoOperation.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Input/Model/EditorInputAction.h"
#include "Editor/Shell/Widget/Model/EditableAssetPath.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"
#include "Editor/Shell/Widget/Model/EditorWidgetStateSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include "Foundation/Reflection/PropertyEditorMetadata.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        struct EditorWidgetsInternal
        {
            static constexpr float32 kHeaderButtonExtraWidth         = 3.0f;
            static constexpr float32 kSelectedHeaderAlpha            = 0.85f;
            static constexpr float32 kSelectedHeaderHoverBrightness  = 1.15f;
            static constexpr float32 kSelectedHeaderActiveBrightness = 1.30f;
            static constexpr float32 kHeaderHoverAlpha               = 0.70f;
            static constexpr float32 kHeaderActiveAlpha              = 0.90f;
            static constexpr float32 kActiveToggleOffsetLines        = 2.2f;
            static constexpr float32 kClearButtonWidth               = 24.0f;
            static constexpr float32 kClearButtonGap                 = 4.0f;

            /** @brief 64 비트 id 를 바이트째 id 스택에 넣습니다 — `PushID( int )` 는 위 32 비트를 버려 위 비트만 다른 오브젝트 · 컴포넌트 id 가 같은 위젯 id 가 된다. */
            static void pushID64( uint64 id )
            {
                const char* const pBegin = reinterpret_cast<const char*>( &id );
                ImGui::PushID( pBegin, pBegin + sizeof( id ) );
            }

            /**
             * @brief 숫자 칸(InputScalar)의 글 칸 부분에 시험 레이블을 찍습니다. 단계 단추가 있으면 마지막 항목은 글 칸과 `-` · `+` 를 묶은 그룹이라
             *        가운데를 누르면 단추를 누른다 — ImGui 의 배치(글 칸 폭 = 전체 - 2 × (단추 + 안쪽 간격))대로 단추 몫을 뺀다.
             */
            static void recordNumberFieldMark( const utf8* pMark, bool bStepButtons )
            {
                if ( pMark == nullptr )
                    return;
                const ImVec2  min      = ImGui::GetItemRectMin();
                const ImVec2  max      = ImGui::GetItemRectMax();
                const float32 buttons  = bStepButtons ? 2.0f * ( ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x ) : 0.0f;
                const float32 fieldMax = max.x - buttons > min.x ? max.x - buttons : max.x;
                EditorAutomationTags::recordRect( pMark, float2{ min.x, min.y }, float2{ fieldMax, max.y } );
            }

            /** @brief ImGui 글꼴로 글자열 너비를 측정합니다. */
            static float32 measureImGuiText( string_view text ) { return ImGui::CalcTextSize( text.data(), text.data() + text.size() ).x; }

            /** @brief 이 글자 뒤에서 줄을 끊어도 되는가(단어 경계)입니다. */
            static bool isBreakAfter( utf8 character ) { return character == ' ' || character == '_' || character == '-' || character == '.'; }

            /** @brief 나눈 줄 목록입니다. 줄 수가 둘 안팎인 타일 이름 · 행 이름이 프레임마다 그려지므로 인라인 버퍼로 힙 할당을 없앤다(넘으면 힙). */
            using LineList = small_vector<string_view, 4>;

            /** @brief 줄 머리의 공백을 건너뜁니다. */
            static string_view skipLeadingSpace( string_view text )
            {
                size_t offset = 0;
                while ( offset < text.size() && text[offset] == ' ' )
                {
                    ++offset;
                }
                return text.substr( offset );
            }

            /**
             * @brief @p text 를 @p width 안의 줄로 최대 @p maxLineCount 개 나눠 @p outListLine 에 채웁니다(먼저 비운다).
             * @details 끊는 위치는 공백 · '_' · '-' · '.' 뒤가 먼저이고, 없을 때만 글자 단위입니다. ImGui 의 TextWrap 은 공백만 보므로 `nilecity` 같은 이름이
             *          글자 가운데서 끊긴다. 마지막 줄은 넘쳐도 남은 전부다(말줄임은 `drawClampedLabel` 이 한다). 줄 머리의 공백은 버린다. 빈 글은 빈 줄 하나다.
             *          UTF-8 글자 가운데서 끊지 않는다.
             */
            static void breakLines( string_view text, float32 width, uint32 maxLineCount, LineList& outListLine )
            {
                outListLine.clear();
                const bool bCannotWrapLabel = text.empty() || maxLineCount == 0;
                if ( bCannotWrapLabel )
                {
                    outListLine.push_back( text );
                    return;
                }

                string_view remaining = text;
                while ( outListLine.size() + 1 < maxLineCount && measureImGuiText( remaining ) > width )
                {
                    // 폭에 들어가는 가장 긴 앞부분(글자 경계)을 찾는다. 첫 글자는 넘쳐도 싣는다 — 빈 줄이 끝없이 생기지 않게.
                    // 앞부분 폭은 길수록 줄지 않으므로 두 배씩 늘려 넘치는 자리를 잡고 그 사이를 이분 탐색한다. 글자마다 앞부분을 다시 재면 줄 길이의 제곱이다.
                    size_t fitEnd = 0;
                    (void)StringUtil::decodeUTF8( remaining, fitEnd );
                    size_t overEnd    = remaining.size(); // 남은 글 전체는 넘친다(반복 조건)
                    size_t step       = 1;
                    bool   bGalloping = true;
                    while ( fitEnd < overEnd )
                    {
                        size_t target = fitEnd + step;
                        if ( bGalloping == false || target >= overEnd )
                        {
                            bGalloping = false;
                            target     = fitEnd + ( overEnd - fitEnd ) / 2;
                        }
                        size_t probe = StringUtil::floorToUTF8Boundary( remaining, target );
                        if ( probe <= fitEnd )
                        {
                            probe = fitEnd;
                            (void)StringUtil::decodeUTF8( remaining, probe ); // 바로 다음 글자 경계
                        }
                        if ( probe >= overEnd )
                            break; // 사이에 글자 경계가 없다
                        if ( measureImGuiText( remaining.substr( 0, probe ) ) > width )
                        {
                            overEnd    = probe;
                            bGalloping = false;
                        }
                        else
                        {
                            fitEnd = probe;
                            step *= 2;
                        }
                    }

                    // 그 안에서 마지막 단어 경계 뒤를 고른다. 없으면 글자 단위다.
                    size_t cut = fitEnd;
                    for ( size_t index = fitEnd; index > 0; --index )
                    {
                        if ( isBreakAfter( remaining[index - 1] ) )
                        {
                            cut = index;
                            break;
                        }
                    }
                    outListLine.push_back( remaining.substr( 0, cut ) );
                    remaining = skipLeadingSpace( remaining.substr( cut ) );
                    if ( remaining.empty() )
                        return;
                }
                outListLine.push_back( remaining );
            }

            /**
             * @brief ImGui 이름표(`"Name###id"`)의 보이는 부분이 있으면 칸 앞(왼쪽)에 흐린 이름표로 그립니다. 앞서 건 다음 항목 폭은 칸에 그대로 남깁니다.
             * @details ImGui 는 보이는 이름표를 칸 오른쪽에 붙여 "Client [v] Target Empty [v] Game" 처럼 이름이 다음 칸의 것으로 읽혔다(ui_audit — Packaging).
             *          글 칸 위젯이 이것으로 이름표를 앞으로 옮기므로 부르는 쪽 열아홉 곳을 고치지 않는다(언리얼 · 유니티 · Godot 모두 이름표는 왼쪽).
             */
            static void drawLeadingLabel( const utf8* pLabel )
            {
                const utf8* pVisibleEnd = ImGui::FindRenderedTextEnd( pLabel );
                if ( pVisibleEnd == pLabel )
                    return;
                ImGuiContext& g            = *ImGui::GetCurrentContext();
                const bool    bHasWidth    = ( g.NextItemData.HasFlags & ImGuiNextItemDataFlags_HasWidth ) != 0;
                const float32 pendingWidth = g.NextItemData.Width;
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled( "%.*s", static_cast<int32>( pVisibleEnd - pLabel ), pLabel );
                ImGui::SameLine();
                if ( bHasWidth )
                    ImGui::SetNextItemWidth( pendingWidth );
            }

            /**
             * @brief InputText 가 요구하는 만큼 `string` 버퍼를 늘려 줍니다.
             * @details ImGui 는 알고 있는 크기를 넘는 입력이 오면 이 콜백으로 되묻습니다. 늘린 뒤 새 주소를 알려 주지 않으면 옛
             *          버퍼를 계속 쓰므로, `Buf` 갱신까지가 한 쌍입니다.
             */
            static int32 resizeStringCallback( ImGuiInputTextCallbackData* pData )
            {
                SW_ASSERT( pData != nullptr && pData->UserData != nullptr ); // ImGui 가 콜백에 늘 주는 값이고 UserData 는 이 파일의 호출이 `string` 으로 넘긴다
                if ( pData->EventFlag != ImGuiInputTextFlags_CallbackResize )
                    return 0;

                string* pText = static_cast<string*>( pData->UserData );

                pText->resize( static_cast<size_t>( pData->BufTextLen ) );
                pData->Buf = pText->data();
                return 0;
            }

            /** @brief 방금 그린 힌트 칸의 결과를 모으고 표시를 남깁니다. @p bEnter 는 입력 위젯의 반환값이다. 두 `drawHintField` 판이 함께 쓴다. */
            static EditorWidgets::HintFieldResult finishHintField( bool bEnter, bool bSubmitOnEnter, const utf8* pMark )
            {
                EditorWidgets::HintFieldResult result;
                result._bSubmitted            = bSubmitOnEnter && bEnter;
                result._bChanged              = ImGui::IsItemEdited();
                result._bDeactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
                if ( pMark != nullptr )
                    EditorAutomationTags::record( pMark );
                return result;
            }

            /** @brief 벡터 컨트롤의 축 버튼이 호버에서 밝아지는 정도(채널마다 더한다)입니다. */
            static constexpr float32 kAxisHoverBrighten = 0.1f;

            /**
             * @brief 벡터 컨트롤의 축 하나(색 버튼 + 드래그 입력)를 그립니다. 버튼을 누르면 값이 `resetValue` 로 돌아갑니다.
             * @return 값이 바뀌었으면 true
             */
            static bool drawAxis( const utf8* pAxisLabel, float32& axisValue, const Color& color, const ImVec2& buttonSize, float32 resetValue, float32 speed )
            {
                bool bChanged{ false };
                ImGui::PushStyleColor( ImGuiCol_Button, EditorColorUtil::toImVec4( color ) );
                const Color hovered{ color._r + kAxisHoverBrighten, color._g + kAxisHoverBrighten, color._b + kAxisHoverBrighten, 1.0f };
                ImGui::PushStyleColor( ImGuiCol_ButtonHovered, EditorColorUtil::toImVec4( hovered ) );
                ImGui::PushStyleColor( ImGuiCol_ButtonActive, EditorColorUtil::toImVec4( color ) );
                if ( EditorWidgets::drawButton( EditorWidgets::ButtonDesc::sizedText( pAxisLabel, EditorSize::measured( buttonSize ) ) ) )
                {
                    axisValue = resetValue;
                    bChanged  = true;
                }
                EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "Vec3AxisReset" ) );
                ImGui::PopStyleColor( 3 );
                ImGui::SameLine();
                {
                    const ScopedEditorID axisID( pAxisLabel );
                    if ( ImGui::DragFloat( "##v", &axisValue, speed, 0.0f, 0.0f, "%.2f" ) )
                        bChanged = true;
                    EditorWidgets::drawTooltip( SW_LOCKEY( "EdCommon", "Vec3AxisDrag" ) );
                }
                ImGui::PopItemWidth(); // drawVector3Control 의 PushMultiItemsWidths 가 축마다 넣은 폭 하나
                ImGui::SameLine();
                return bChanged;
            }

            /**
             * @brief 단추 · 토글 · 고르기 항목 · 메뉴 항목이 함께 쓰는 툴팁입니다. 막힌 항목도 띄우고, 까닭이 있으면 막혔을 때 가장 필요한 글이라 툴팁 대신 그것을 보인다.
             * @details 단축키 글은 띄울 때만 만든다. 보일 글이 하나도 없으면(단축키가 비어 나온 경우 포함) 빈 툴팁을 열지 않는다.
             */
            static void drawItemTooltip( const utf8* pDisabledReason, const utf8* pTooltip, const utf8* pDetail, const EditorButtonShortcut& shortcut )
            {
                const bool  bShowReason = StringUtil::isNullOrEmpty( pDisabledReason ) == false;
                const utf8* pText       = bShowReason ? pDisabledReason : pTooltip;
                const bool  bHasText    = StringUtil::isNullOrEmpty( pText ) == false;
                const bool  bHasDetail  = bShowReason == false && StringUtil::isNullOrEmpty( pDetail ) == false;
                const bool  bHasKey     = bShowReason == false && shortcut._pActionName != nullptr;
                const bool  bHasContent = bHasText || bHasDetail || bHasKey;
                if ( bHasContent == false || EditorWidgets::isTooltipHovered() == false )
                    return;
                string shortcutLabel;
                if ( bHasKey )
                    shortcutLabel = shortcut.makeLabel();
                const bool bHasLine = bHasText || bHasDetail;
                if ( bHasLine == false && shortcutLabel.empty() )
                    return;
                if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
                {
                    const ScopedEditorStyle wrap( EditorWidgets::makeTooltipWrap() );
                    if ( bHasText )
                        ImGui::TextUnformatted( pText );
                    if ( bHasDetail )
                        ImGui::TextUnformatted( pDetail );
                    if ( shortcutLabel.empty() == false )
                        ImGui::TextDisabled( "%s", shortcutLabel.c_str() );
                }
            }

            /** @brief 빈 상태 안내의 큰 그림 한 변입니다(글 줄 높이의 배수 — 글꼴 크기 · UI 배율을 따른다). */
            static constexpr float32 kEmptyStateIconLines = 3.0f;
            /** @brief 큰 그림을 둘 수 있는 빈 영역의 최소 높이(글 줄 수)와 최소 폭(그림 한 변의 배수)입니다. 모자라면 글만 그린다. */
            static constexpr float32 kEmptyStateMinLines        = 8.0f;
            static constexpr float32 kEmptyStateMinWidthInIcons = 3.0f;
            /** @brief 빈 상태 묶음(그림 · 글 · 단추) 위에 두는 여백이 남는 높이에서 차지하는 비율입니다. 0.5 면 한가운데다. */
            static constexpr float32 kEmptyStateTopFraction = 0.35f;
            /** @brief 잰 글 폭에 더하는 줄바꿈 여유(px)입니다. 반올림으로 마지막 낱말이 다음 줄로 넘어가지 않게 한다. */
            static constexpr float32 kEmptyStateWrapSlack = 1.0f;

            static constexpr size_t kCountTextBytes = 64; ///< 건수 글 버퍼(수 둘과 단위)

            /** @brief 건수 글("보이는 수 / 전체 수 단위")을 만듭니다. @p total 이 0 이면 보이는 수만 쓴다. 건수 이름표와 거르개 줄이 같은 꼴을 쓴다. */
            static void formatCountText( uint32 visible, uint32 total, const utf8* pUnit, utf8 ( &outText )[kCountTextBytes] )
            {
                const bool bHasUnit = StringUtil::isNullOrEmpty( pUnit ) == false;
                if ( total == 0 && bHasUnit )
                    formatstring( outText, sizeof( outText ), "%# %#", visible, pUnit );
                else if ( total == 0 )
                    formatstring( outText, sizeof( outText ), "%#", visible );
                else if ( bHasUnit )
                    formatstring( outText, sizeof( outText ), "%# / %# %#", visible, total, pUnit );
                else
                    formatstring( outText, sizeof( outText ), "%# / %#", visible, total );
            }

            /** @brief 표를 열고 열 목록대로 열을 세웁니다. 늘어남 열은 가중치를, 고정 열은 화면 px 폭을 넘긴다. 열렸으면 true 입니다. */
            static bool openTable( const utf8* pID, span<const EditorWidgets::TableColumn> listColumn, int32 flags, const ImVec2& outerSize )
            {
                if ( ImGui::BeginTable( pID, static_cast<int32>( listColumn.size() ), static_cast<ImGuiTableFlags>( flags ), outerSize ) == false )
                    return false;
                for ( const EditorWidgets::TableColumn& column : listColumn )
                {
                    const float32 widthOrWeight = column._stretchWeight > 0.0f ? column._stretchWeight : column._width.toImGui();
                    ImGui::TableSetupColumn( column._pLabel, static_cast<ImGuiTableColumnFlags>( column._flags ), widthOrWeight, static_cast<ImGuiID>( column._userID ) );
                }
                return true;
            }

            /**
             * @brief Color 색상을 편집할 수 있는 일관된 색상 편집기 위젯을 그립니다.
             */
            static bool drawColorEdit( const utf8* pLabel, Color& color )
            {
                const ScopedEditorID colorID( pLabel );
                if ( StringUtil::isNullOrEmpty( pLabel ) == false )
                    EditorWidgets::drawPropertyRowLabel( pLabel );
                else
                    ImGui::SetNextItemWidth( -1.0f );
                float32 pArrColor[4]{ color._r, color._g, color._b, color._a };
                bool    bChanged{ false };
                if ( ImGui::ColorEdit4( "##color", pArrColor, ImGuiColorEditFlags_AlphaBar ) )
                {
                    color._r = pArrColor[0];
                    color._g = pArrColor[1];
                    color._b = pArrColor[2];
                    color._a = pArrColor[3];
                    bChanged = true;
                }
                return bChanged;
            }
        };

        struct EditorButtonShapeOps
        {
            /** @brief 단추 모양 하나의 그리기(`draw`)와 폭(`measure`)입니다. 모양을 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
            template <EditorButtonType kType>
            struct Of;

            static constexpr bool kShowsState     = false;
            static constexpr bool kMutedAtDefault = false;

            /** @brief 정사각 아이콘 단추입니다. 툴바 · 행 아이콘은 상자 없이 둔다(언리얼 · 유니티 뷰포트 툴바). */
            static bool drawSquareIcon( const EditorWidgets::ButtonDesc& desc, const utf8* pIcon, bool bActiveFill )
            {
                const float32 side = ImGui::GetFrameHeight();
                ImGui::PushStyleColor( ImGuiCol_Button, bActiveFill ? EditorColorUtil::toImVec4( SW_THEME_COLOR( "Base", "ToggleActive" ) ) : ImVec4{ 0.0f, 0.0f, 0.0f, 0.0f } );
                bool bPressed = false;
                {
                    const ScopedEditorStyle noBorder{
                        { ImGuiStyleVar_FrameBorderSize, EditorPx{ 0.0f } }
                    };
                    const ScopedEditorID buttonID( desc._pID );
                    bPressed = ImGui::Button( pIcon, ImVec2{ side, side } );
                }
                ImGui::PopStyleColor();
                return bPressed;
            }

            static float32 measureLabel( const EditorWidgets::ButtonDesc& desc ) { return EditorChrome::measureSmallButton( desc._pID ); }
            /** @brief 아이콘 · 화살표 단추는 한 변이 줄 높이인 정사각이다. */
            static float32 measureSquare( const EditorWidgets::ButtonDesc& ) { return EditorChrome::measureArrowButton(); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::Chip> : EditorButtonShapeOps
        {
            static bool draw( const EditorWidgets::ButtonDesc& desc )
            {
                const Color& color = desc._bOn ? SW_THEME_COLOR( "Base", "ToggleActive" ) : SW_THEME_COLOR( "Base", "ToggleInactive" );
                ImGui::PushStyleColor( ImGuiCol_Button, EditorColorUtil::toImVec4( color ) );
                const bool bPressed = ImGui::Button( desc._pID );
                ImGui::PopStyleColor();
                return bPressed;
            }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return measureLabel( desc ); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::Text> : EditorButtonShapeOps
        {
            static bool    draw( const EditorWidgets::ButtonDesc& desc ) { return ImGui::Button( desc._pID, desc._size.toImGui() ); }
            static float32 measure( const EditorWidgets::ButtonDesc& desc )
            {
                const float32 fixedWidth = desc._size.toImGui().x;
                return fixedWidth > 0.0f ? fixedWidth : EditorChrome::measureSmallButton( desc._pID );
            }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::SmallText> : EditorButtonShapeOps
        {
            static bool    draw( const EditorWidgets::ButtonDesc& desc ) { return ImGui::SmallButton( desc._pID ); }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return measureLabel( desc ); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::Icon> : EditorButtonShapeOps
        {
            /** @brief 상태를 아이콘이 보이지 않는 `Icon` 만 켜졌을 때 중립 단계 바탕을 깐다. */
            static bool    draw( const EditorWidgets::ButtonDesc& desc ) { return drawSquareIcon( desc, desc._pIcon, desc._bOn ); }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return measureSquare( desc ); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::StateIcon> : EditorButtonShapeOps
        {
            static constexpr bool kShowsState = true;

            static bool    draw( const EditorWidgets::ButtonDesc& desc ) { return drawSquareIcon( desc, desc._bOn ? desc._pIcon : desc._pIconOff, false ); }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return measureSquare( desc ); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::RowStateIcon> : EditorButtonShapeOps::Of<EditorButtonType::StateIcon>
        {
            static constexpr bool kMutedAtDefault = true;
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::Small> : EditorButtonShapeOps
        {
            static bool draw( const EditorWidgets::ButtonDesc& desc )
            {
                EditorChrome::sameLineIfFits( EditorChrome::measureSmallButton( desc._pIcon ) );
                const ScopedEditorID buttonID( desc._pID );
                return ImGui::SmallButton( desc._pIcon );
            }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return EditorChrome::measureSmallButton( desc._pIcon ); }
        };

        template <>
        struct EditorButtonShapeOps::Of<EditorButtonType::Arrow> : EditorButtonShapeOps
        {
            static bool    draw( const EditorWidgets::ButtonDesc& desc ) { return ImGui::ArrowButton( desc._pID, desc._arrowDir ); }
            static float32 measure( const EditorWidgets::ButtonDesc& desc ) { return measureSquare( desc ); }
        };

        /** @brief 단추 모양 하나의 줄입니다. */
        struct EditorButtonShapeInfo
        {
            bool ( *_pDraw )( const EditorWidgets::ButtonDesc& );
            float32 ( *_pMeasure )( const EditorWidgets::ButtonDesc& ); ///< 앞 항목에 이어 그릴 때 드는 폭
            bool _bShowsState;                                          ///< 꺼짐 아이콘 · 툴팁이 따로 있다
            bool _bMutedAtDefault;                                      ///< 기본 상태(`_bOn == _bDefaultOn`)면 흐린 글자색
        };

        constexpr auto kArrButtonShape = EnumArray<EditorButtonType, EditorButtonShapeInfo>::makeEach( []( auto key )
        {
            using Shape = EditorButtonShapeOps::Of<decltype( key )::value>;
            return EditorButtonShapeInfo{ &Shape::draw, &Shape::measure, Shape::kShowsState, Shape::kMutedAtDefault };
        } );
    } // namespace

    EditorButtonShortcut EditorButtonShortcut::ofAction( EditorInputAction action )
    {
        return { EditorShortcutMap::getActionName( action ) };
    }

    string EditorButtonShortcut::makeLabel() const
    {
        string label;
        if ( _pActionName != nullptr )
            EditorSubsystem::getInEditorScope<EditorInputActionSubsystem>().getShortcuts().formatShortcutLabel( _pActionName, label );
        return label;
    }

    EditInteraction EditorWidgets::getEditInteraction()
    {
        const bool bActive = ImGui::GetCurrentContext() != nullptr && ImGui::IsAnyItemActive();
        return bActive ? EditInteraction::Continuous : EditInteraction::Commit;
    }

    uint32 EditorWidgets::drawVector3Control( const utf8* pLabel, float3& values, float32 resetValue, EditorWidth labelWidth, float32 speed )
    {
        const ScopedEditorID labelID( pLabel );

        // 라벨 열은 열 API(`ImGui::Columns`, 낡은 API) 대신 고정 폭 들여쓰기로 둔다 — 열은 끌 수 있는 경계를 그려, 경계가 값 칸 위에 놓이면
        // 값을 끄는 입력이 열 크기를 바꿨다(editor.inspector_undo_scale 의 끌기가 값을 쓰지 못했다). 라벨 폭만 필요하니 열이 할 일이 없다.
        // 숨김 라벨(`##…`)은 id 로만 쓴다 — 속성 격자는 라벨을 이미 그렸으므로 글도 라벨 폭도 두지 않는다(두면 값 칸이 패널 밖으로 밀린다).
        if ( ImGui::FindRenderedTextEnd( pLabel ) != pLabel )
        {
            const float32 valueStartX = ImGui::GetCursorPosX() + labelWidth.toImGui();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted( pLabel, ImGui::FindRenderedTextEnd( pLabel ) );
            ImGui::SameLine( valueStartX );
        }

        ImGui::PushMultiItemsWidths( 3, ImGui::GetContentRegionAvail().x ); // 축마다 `drawAxis` 가 하나씩 뺀다(어댑터라 원시 짝을 쓴다 — 나누는 식은 ImGui 를 따른다)
        uint32            changedAxes{ 0 };
        ImGuiLastItemData firstValueItem;
        {
            const ScopedEditorStyle noSpacing{
                { ImGuiStyleVar_ItemSpacing, EditorPx{ 0.0f }, EditorPx{ 0.0f } }
            };

            const float32 lineHeight = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2.0f;
            const ImVec2  buttonSize{ lineHeight + EditorWidgetsInternal::kHeaderButtonExtraWidth, lineHeight };

            // 세 축을 모두 그린다(고친 축마다 비트 하나).
            if ( EditorWidgetsInternal::drawAxis( "X", values._x, SW_THEME_COLOR( "Viewport", "AxisX" ), buttonSize, resetValue, speed ) )
                changedAxes |= 1u << 0;
            // 마지막 항목을 X 값 칸으로 남긴다 — 행 뒤에 표지를 남기는 쪽(인스펙터 그리드 `inspector.property.*`)이 끄는 자리가 값 칸이어야 한다.
            firstValueItem = ImGui::GetCurrentContext()->LastItemData;
            if ( EditorWidgetsInternal::drawAxis( "Y", values._y, SW_THEME_COLOR( "Viewport", "AxisY" ), buttonSize, resetValue, speed ) )
                changedAxes |= 1u << 1;
            if ( EditorWidgetsInternal::drawAxis( "Z", values._z, SW_THEME_COLOR( "Viewport", "AxisZ" ), buttonSize, resetValue, speed ) )
                changedAxes |= 1u << 2;
        }
        ImGui::NewLine(); // drawAxis 가 마지막 축 뒤에도 SameLine 을 남겼다 — 다음 행은 새 줄에서
        ImGui::GetCurrentContext()->LastItemData = firstValueItem;
        return changedAxes;
    }

    ScopedEditorTreeNode EditorWidgets::beginComponentCard( const utf8* pName, uint64 id, bool* pBActive, bool* pBRemoveRequested, bool bAccent )
    {
        constexpr ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed |
                                             ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap |
                                             ImGuiTreeNodeFlags_FramePadding;

        EditorWidgetsInternal::pushID64( id );
        if ( bAccent )
        {
            const Color accent = SW_THEME_COLOR( "Base", "Accent" );
            ImGui::PushStyleColor( ImGuiCol_Header, EditorColorUtil::toImVec4( accent.withAlpha( EditorWidgetsInternal::kSelectedHeaderAlpha ) ) );
            ImGui::PushStyleColor( ImGuiCol_HeaderHovered, EditorColorUtil::toImVec4( accent.scaleBrightness( EditorWidgetsInternal::kSelectedHeaderHoverBrightness ).withAlpha( 1.0f ) ) );
            ImGui::PushStyleColor( ImGuiCol_HeaderActive, EditorColorUtil::toImVec4( accent.scaleBrightness( EditorWidgetsInternal::kSelectedHeaderActiveBrightness ).withAlpha( 1.0f ) ) );
        }
        else
        {
            const Color headerColor = SW_THEME_COLOR( "Base", "HeaderBg" );
            const Color accent      = SW_THEME_COLOR( "Base", "Accent" );
            ImGui::PushStyleColor( ImGuiCol_Header, EditorColorUtil::toImVec4( headerColor.withAlpha( 1.0f ) ) );
            ImGui::PushStyleColor( ImGuiCol_HeaderHovered, EditorColorUtil::toImVec4( accent.withAlpha( EditorWidgetsInternal::kHeaderHoverAlpha ) ) );
            ImGui::PushStyleColor( ImGuiCol_HeaderActive, EditorColorUtil::toImVec4( accent.withAlpha( EditorWidgetsInternal::kHeaderActiveAlpha ) ) );
        }

        float32 lineHeight = 0.0f;
        float32 availX     = 0.0f;
        bool    bOpen      = false;
        {
            const ScopedEditorStyle padding{
                { ImGuiStyleVar_FramePadding, EditorPx{ 4.0f }, EditorPx{ 4.0f } }
            };
            lineHeight = ImGui::GetFontSize() + ImGui::GetStyle().FramePadding.y * 2.0f;
            availX     = ImGui::GetContentRegionAvail().x;
            bOpen      = ImGui::TreeNodeEx( "hdr", flags, "%s", pName );
        }
        ImGui::PopStyleColor( 3 );

        if ( pBActive != nullptr )
        {
            ImGui::SameLine( availX - lineHeight * EditorWidgetsInternal::kActiveToggleOffsetLines );
            EditorWidgets::drawToggle( { EditorToggleType::Checkbox, "##active", pBActive } );
            drawTooltip( SW_LOCKEY( "EdCommon", "ComponentCardActive" ) );
        }

        if ( pBRemoveRequested != nullptr )
        {
            ImGui::SameLine( availX - lineHeight * 0.5f );
            if ( drawButton( ButtonDesc::sizedText( "+", EditorSize::measured( lineHeight, lineHeight ) ) ) )
                EditorInputGUI::openPopup( "ComponentSettings" );
            drawTooltip( SW_LOCKEY( "EdCommon", "ComponentCardOptions" ) );

            if ( const ScopedEditorPopup popup = EditorInputGUI::beginPopup( "ComponentSettings" ) )
            {
                if ( EditorWidgets::drawMenuItem( { SW_LOCKEY( "EdLabel", "RemoveComponent" ) } ) )
                    *pBRemoveRequested = true;
            }
        }

        return ScopedEditorTreeNode{ bOpen, bOpen, true }; // 머리의 id 는 닫힌 카드도 범위 끝까지 든다
    }

    void EditorWidgets::drawSectionHeader( const utf8* pTitle, const utf8* pSubtitle )
    {
        ImGui::TextUnformatted( pTitle );
        if ( StringUtil::isNullOrEmpty( pSubtitle ) == false )
            ImGui::TextDisabled( "%s", pSubtitle );
        ImGui::Separator();
    }

    optional<GizmoToolState> EditorWidgets::drawGizmoOperationControls( const utf8* pMarkScope, const GizmoToolState& current, bool bVertical )
    {
        // 세 엔진 모두 이동 · 회전 · 크기를 아이콘 단추로 둔다 — 글자 라디오는 좁은 뷰포트에서 잘린다.
        struct GizmoButton
        {
            const utf8*       _pID{};
            EditorIconName    _pIconName;
            const utf8*       _pMarkSuffix{};
            const utf8*       _pTooltipKey{}; ///< 지금 문화권의 글은 그릴 때 찾는다
            EditorInputAction _action{};
        };
        static constexpr auto    kArrGizmoButton = EnumArray<GizmoOperation, GizmoButton>::makeKeyed( {
            {GizmoOperation::Translate, { "##gizmoTranslate", SW_EDITOR_ICON_NAME( "Translate" ), ".translate", SW_LOCKEYREF( "EdCommon", "GizmoTranslate" ), EditorInputAction::ViewportGizmoTranslate }},
            {   GizmoOperation::Rotate,                { "##gizmoRotate", SW_EDITOR_ICON_NAME( "Rotate" ), ".rotate", SW_LOCKEYREF( "EdCommon", "GizmoRotate" ), EditorInputAction::ViewportGizmoRotate }},
            {    GizmoOperation::Scale,                     { "##gizmoScale", SW_EDITOR_ICON_NAME( "Scale" ), ".scale", SW_LOCKEYREF( "EdCommon", "GizmoScale" ), EditorInputAction::ViewportGizmoScale }},
        } );
        optional<GizmoToolState> changed;
        for ( const GizmoOperation buttonOperation : EnumRange<GizmoOperation>{} )
        {
            const GizmoButton& button   = kArrGizmoButton[buttonOperation];
            const utf8* const  pTooltip = LocalizedText::find( button._pTooltipKey, button._pTooltipKey );
            ButtonDesc         desc{ EditorButtonType::Icon, button._pID, current._operation == buttonOperation, EditorIconGlyphTable::findGlyphByName( button._pIconName ), pTooltip };
            desc._shortcut = EditorButtonShortcut::ofAction( button._action );
            if ( drawButton( desc ) )
                changed = GizmoToolState{ buttonOperation, current._bLocalSpace };
            EditorAutomationTags::recordFormat( "%#%#", pMarkScope, button._pMarkSuffix );
            if ( bVertical == false )
                ImGui::SameLine();
        }

        if ( drawButton( { EditorButtonType::StateIcon, "##gizmoSpace", current._bLocalSpace, SW_EDITOR_ICON( "Axes" ), SW_LOCKEY( "EdCommon", "GizmoLocalSpace" ),
                           SW_EDITOR_ICON( "Globe" ), SW_LOCKEY( "EdCommon", "GizmoWorldSpace" ) } ) )
            changed = GizmoToolState{ current._operation, current._bLocalSpace == false };
        EditorAutomationTags::recordFormat( "%#.space", pMarkScope );
        return changed;
    }

    void EditorWidgets::drawToolbarSeparator()
    {
        ImGui::SameLine();
        ImGui::SeparatorEx( ImGuiSeparatorFlags_Vertical );
        ImGui::SameLine();
    }

    bool EditorWidgets::drawButton( const ButtonDesc& desc )
    {
        const bool                   bDisabled = desc._pDisabledReason != nullptr;
        const EditorButtonShapeInfo& shape     = kArrButtonShape[desc._shape];
        const bool                   bStateOff = shape._bShowsState && desc._bOn == false;
        const bool                   bMuted    = shape._bMutedAtDefault && desc._bOn == desc._bDefaultOn;
        bool                         bPressed  = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bDisabled );
            ScopedEditorStyle        mutedText;
            if ( bMuted )
                mutedText.push( ScopedEditorStyle::ColorValue{ ImGuiCol_Text, SW_THEME_COLOR( "Base", "TextMuted" ) } );
            bPressed = shape._pDraw( desc );
        }
        EditorWidgetsInternal::drawItemTooltip( desc._pDisabledReason, bStateOff ? desc._pTooltipOff : desc._pTooltip, desc._pTooltipDetail, desc._shortcut );
        return bPressed && bDisabled == false;
    }

    bool EditorWidgets::drawInlineButton( const ButtonDesc& desc )
    {
        EditorChrome::sameLineIfFits( kArrButtonShape[desc._shape]._pMeasure( desc ) );
        return drawButton( desc );
    }

    void EditorWidgets::drawClampedLabel( string_view text, const EditorWidth& labelWidth, uint32 maxLineCount )
    {
        const float32                   width = labelWidth.computeScreen();
        EditorWidgetsInternal::LineList listLine;
        EditorWidgetsInternal::breakLines( text, width, maxLineCount, listLine );
        ImDrawList*   pDrawList  = ImGui::GetWindowDrawList();
        const float32 lineHeight = ImGui::GetTextLineHeight();
        ImVec2        cursor     = ImGui::GetCursorScreenPos();
        for ( size_t index = 0; index < listLine.size(); ++index )
        {
            const string_view line  = listLine[index];
            const bool        bLast = index + 1 == listLine.size();
            const ImVec2      lineMax{ cursor.x + width, cursor.y + lineHeight };
            if ( bLast )
                ImGui::RenderTextEllipsis( pDrawList, cursor, lineMax, lineMax.x, line.data(), line.data() + line.size(), nullptr );
            else
                pDrawList->AddText( cursor, ImGui::GetColorU32( ImGuiCol_Text ), line.data(), line.data() + line.size() );
            cursor.y += lineHeight;
        }
        const uint32 rowCount = maxLineCount > 0 ? maxLineCount : 1u;
        ImGui::Dummy( ImVec2{ width, lineHeight * static_cast<float32>( rowCount ) } );
        // 마지막 줄이 넘쳤거나(말줄임) 줄 수가 모자라 남은 글이 있으면 전체 이름을 툴팁으로 보인다.
        const bool bLastLineOverflows = listLine.empty() == false && EditorWidgetsInternal::measureImGuiText( listLine.back() ) > width;
        if ( bLastLineOverflows && isTooltipHovered() )
            showTooltip( text );
    }

    void EditorWidgets::drawEmptyHint( const utf8* pText )
    {
        SW_ASSERT( pText != nullptr ); // 안내문은 부르는 쪽이 현지화 글로 준다
        // 안내문은 패널 폭에서 줄바꿈한다. 한 줄로 두면 좁은 도크에서 다음 행동을 알려 주는 뒷부분이 잘린다(UX 감사).
        ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ) );
        ImGui::TextWrapped( "%s", pText );
        ImGui::PopStyleColor();
    }

    void EditorWidgets::drawNoSearchResultHint( string_view filter )
    {
        if ( filter.empty() )
        {
            drawEmptyHint( SW_LOCKEY( "EdCommon", "NoMatches" ) );
            return;
        }
        recordNoSearchResultHint( static_cast<uint32>( ImGui::GetFrameCount() ) );

        // 필터를 서식 인자로 넘긴다. 그래서 검색어에 '{' · '%' 가 들어와도 서식으로 해석되지 않는다.
        // 검색어가 그대로인 동안(결과가 없는 프레임마다) 다시 포맷하지 않는다.
        ImGui::TextDisabled( "%s", findNoSearchResultText( filter ).c_str() );
    }

    bool EditorWidgets::isCurrentOrPreviousFrame( optional<int32> frame )
    {
        const int32 now = ImGui::GetFrameCount();
        return frame.has_value() && *frame <= now && now - *frame <= 1;
    }

    bool EditorWidgets::wasFilteredNoResultHintDrawnRecently()
    {
        const uint32 frame = getFilteredNoResultHintFrame();
        return frame != 0 && isCurrentOrPreviousFrame( static_cast<int32>( frame ) );
    }

    void EditorWidgets::drawCountLabel( uint32 visible, uint32 total, const utf8* pUnit )
    {
        utf8 countText[EditorWidgetsInternal::kCountTextBytes];
        EditorWidgetsInternal::formatCountText( visible, total, pUnit, countText );
        ImGui::TextDisabled( "%s", countText );
    }

    void EditorWidgets::drawPanelStatus( const utf8* pText )
    {
        if ( StringUtil::isNullOrEmpty( pText ) )
            return;
        ImGui::Separator();
        ImGui::TextDisabled( "%s", pText );
    }

    bool EditorWidgets::drawSearchField( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, EditorWidth width,
                                         bool bShowClear, const utf8* pMark )
    {
        SW_ASSERT( pID != nullptr && pBuffer != nullptr && bufferBytes > 0 ); // 버퍼 · id 는 필수다. 없으면 조용히 건너뛰지 않고 멈춘다

        const ScopedEditorID searchID( pID );
        if ( width.isFill() == false )
        {
            width.applyToNextItem();
        }
        else
        {
            const float32     avail          = ImGui::GetContentRegionAvail().x - width.getTrailing();
            const float32     clearWidth     = bShowClear ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
            constexpr float32 kMinFieldWidth = 4.0f; ///< 지우기 단추를 빼고도 입력란에 남아야 하는 최소 폭
            ImGui::SetNextItemWidth( ( avail > clearWidth + kMinFieldWidth ) ? ( avail - clearWidth ) : avail );
        }

        const utf8* pHintText = ( pHint != nullptr ) ? pHint : SW_LOCKEY( "EdCommon", "SearchHint" );
        bool        bChanged  = ImGui::InputTextWithHint( "##search", pHintText, pBuffer, bufferBytes );
        if ( pMark != nullptr )
            EditorAutomationTags::record( pMark );
        if ( bShowClear )
        {
            ImGui::SameLine();
            // 글자 "X" 대신 닫기 아이콘을 상자 없이(아이콘 토글과 같은 모양) 둔다.
            if ( drawButton( { EditorButtonType::StateIcon, "##clear", true, SW_EDITOR_ICON( "Close" ), SW_LOCKEY( "EdCommon", "SearchClear" ) } ) &&
                 pBuffer[0] != '\0' )
            {
                pBuffer[0] = '\0';
                bChanged   = true;
            }
        }
        return bChanged;
    }

    void EditorWidgets::drawChip( const utf8* pLabel, const Color& color )
    {
        ImGui::PushStyleColor( ImGuiCol_Button, EditorColorUtil::toImVec4( color ) );
        ImGui::PushStyleColor( ImGuiCol_ButtonHovered, EditorColorUtil::toImVec4( color ) );
        ImGui::PushStyleColor( ImGuiCol_ButtonActive, EditorColorUtil::toImVec4( color ) );
        EditorWidgets::drawButton( { EditorButtonType::SmallText, pLabel } );
        ImGui::PopStyleColor( 3 );
    }

    void EditorWidgets::drawMixedMark( const utf8* pCount )
    {
        ImGui::TextDisabled( "\xe2\x80\x94%s%s", pCount[0] != '\0' ? " " : "", pCount );
        drawTooltip( SW_LOCKEY( "EditorInspector", "MultipleValues" ) );
    }

    const EditorWidgets::IntegerRow* EditorWidgets::drawIntegerRows( span<const IntegerRow> listRow, float32 widthColumns, int32& outValue )
    {
        for ( const IntegerRow& row : listRow )
        {
            const ScopedEditorID idScope( row._label.c_str() );
            int32                value = row._value;
            drawPropertyRowLabel( row._label.c_str() );
            if ( widthColumns > 0.0f )
                EditorChrome::setNextItemWidthColumns( widthColumns );
            const bool bEntered = inputInt( SW_WIDGET_ID( "##integerRow" ), &value, 1, kImGuiDefaultIntStepFast, ImGuiInputTextFlags_EnterReturnsTrue, row._pMark );
            if ( bEntered && value != row._value )
            {
                outValue = value;
                return &row;
            }
        }
        return nullptr;
    }

    void EditorWidgets::drawPropertyRowLabel( const utf8* pLabel, const utf8* pTooltip )
    {
        const float32 columnWidth = SW_THEME_METRIC( "Layout", "PropertyLabelWidth" ) * EditorThemeUtil::getDPIScale(); // 예전 고정 120px 은 DPI 를 몰랐다
        const utf8*   pText       = pLabel != nullptr ? pLabel : "";
        ImGui::AlignTextToFramePadding();
        // 라벨은 열 폭 안에서 말줄임으로 자른다 — 길면 입력 칸 위에 겹쳐 그려졌다(ui_audit). 잘렸을 때만 전체 라벨을 툴팁에 더한다.
        const float32 labelWidth = columnWidth - ImGui::GetStyle().ItemSpacing.x;
        const ImVec2  textSize   = ImGui::CalcTextSize( pText );
        const bool    bClipped   = textSize.x > labelWidth;
        const ImVec2  cursor     = ImGui::GetCursorScreenPos();
        const float32 textY      = cursor.y + ImGui::GetStyle().FramePadding.y;
        const ImVec2  textMax{ cursor.x + labelWidth, textY + textSize.y };
        ImGui::PushStyleColor( ImGuiCol_Text, ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled ) );
        ImGui::RenderTextEllipsis( ImGui::GetWindowDrawList(), ImVec2{ cursor.x, textY }, textMax, textMax.x, pText, nullptr, &textSize );
        ImGui::PopStyleColor();
        ImGui::Dummy( ImVec2{ bClipped ? labelWidth : textSize.x, ImGui::GetFrameHeight() } );
        const bool bHasTooltip = bClipped || StringUtil::isNullOrEmpty( pTooltip ) == false;
        if ( bHasTooltip && isTooltipHovered() )
        {
            if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
            {
                const ScopedEditorStyle wrap( makeTooltipWrap() );
                if ( bClipped )
                    ImGui::TextUnformatted( pText );
                if ( StringUtil::isNullOrEmpty( pTooltip ) == false )
                    ImGui::TextDisabled( "%s", pTooltip );
            }
        }
        ImGui::SameLine( columnWidth );
        ImGui::SetNextItemWidth( -1.0f );
    }

    void EditorWidgets::drawInlineLabel( const utf8* pLabel, const utf8* pTooltip )
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled( "%s", pLabel );
        drawTooltip( pTooltip );
        ImGui::SameLine();
    }

    bool EditorWidgets::drawEmptyState( const utf8* pIcon, const utf8* pText, const utf8* pActionLabel )
    {
        SW_ASSERT( pText != nullptr ); // 안내문은 부르는 쪽이 현지화 글로 준다
        const bool    bHasAction = StringUtil::isNullOrEmpty( pActionLabel ) == false;
        const ImVec2  avail      = ImGui::GetContentRegionAvail();
        const float32 lineHeight = ImGui::GetTextLineHeightWithSpacing();
        const float32 iconSide   = lineHeight * EditorWidgetsInternal::kEmptyStateIconLines;
        // 큰 그림은 자리가 넉넉한 빈 영역에만 둔다 — 좁은 도크 · 목록 안의 한 줄 자리는 글만 남긴다.
        const bool bTallEnough = avail.y >= lineHeight * EditorWidgetsInternal::kEmptyStateMinLines;
        const bool bWideEnough = avail.x >= iconSide * EditorWidgetsInternal::kEmptyStateMinWidthInIcons;
        const bool bShowsIcon  = StringUtil::isNullOrEmpty( pIcon ) == false && bTallEnough && bWideEnough;
        if ( bShowsIcon == false )
        {
            drawEmptyHint( pText );
            return bHasAction && drawButton( { EditorButtonType::Text, pActionLabel } );
        }
        recordEmptyStateIcon( static_cast<uint32>( ImGui::GetCurrentWindow()->RootWindow->ID ), static_cast<uint32>( ImGui::GetFrameCount() ) ); // 안내가 자식 창 안에 있어도 패널 창으로 적는다

        const float32 wrapWidth   = MathUtil::min( avail.x, EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "TooltipWrapEm" ) ) );
        const ImVec2  textSize    = ImGui::CalcTextSize( pText, nullptr, false, wrapWidth );
        const float32 blockHeight = iconSide + textSize.y + ( bHasAction ? ImGui::GetFrameHeightWithSpacing() : 0.0f );
        // 묶음(그림 · 글 · 단추)은 영역 가운데보다 조금 위에 둔다 — 눈이 먼저 가는 자리다(유니티 · Godot 의 빈 뷰 안내).
        const float32 topOffset = MathUtil::max( 0.0f, ( avail.y - blockHeight ) * EditorWidgetsInternal::kEmptyStateTopFraction );
        const ImVec2  origin    = ImGui::GetCursorScreenPos();
        const ImVec4  muted     = ImGui::GetStyleColorVec4( ImGuiCol_TextDisabled );
        EditorThemeUtil::drawCenteredGlyph( ImGui::GetWindowDrawList(), float2{ origin.x, origin.y + topOffset }, float2{ origin.x + avail.x, origin.y + topOffset + iconSide }, pIcon,
                                            EditorColorUtil::fromImVec4( muted ), 1.0f );
        ImGui::Dummy( ImVec2{ avail.x, topOffset + iconSide } );

        // 글은 줄바꿈한 묶음을 가운데에 둔다(한 줄이면 그 줄이 가운데다). 줄바꿈 자리는 잰 폭에 건다 — 잴 때와 그릴 때 줄이 갈리지 않는다.
        const float32 textStartX = ImGui::GetCursorPosX() + MathUtil::max( 0.0f, ( avail.x - textSize.x ) * 0.5f );
        ImGui::SetCursorPosX( textStartX );
        ImGui::PushTextWrapPos( textStartX + textSize.x + EditorWidgetsInternal::kEmptyStateWrapSlack );
        ImGui::PushStyleColor( ImGuiCol_Text, muted );
        ImGui::TextUnformatted( pText );
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        if ( bHasAction == false )
            return false;
        ImGui::SetCursorPosX( ImGui::GetCursorPosX() + MathUtil::max( 0.0f, ( avail.x - EditorChrome::measureSmallButton( pActionLabel ) ) * 0.5f ) );
        return drawButton( { EditorButtonType::Text, pActionLabel } );
    }

    bool EditorWidgets::wasEmptyStateIconDrawnRecently( uint32 windowID )
    {
        const uint32 frame = getEmptyStateIconFrame( windowID );
        return frame != 0 && isCurrentOrPreviousFrame( static_cast<int32>( frame ) );
    }

    bool EditorWidgets::beginAdvancedSection( const utf8* pID )
    {
        SW_ASSERT( pID != nullptr ); // 펼침 상태 키는 필수다
        // 머리글 이름표는 "Advanced" 하나로 모든 패널이 같다(용어 일관성). 펼침 상태 키는 @p pID 라 언어를 바꿔도 유지된다.
        return ImGui::CollapsingHeader( EditorThemeUtil::makeStableLabel( SW_LOCKEY( "EdCommon", "Advanced" ), pID ), ImGuiTreeNodeFlags_None );
    }

    bool EditorWidgets::drawFilterBar( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, uint32 visible, uint32 total, const utf8* pUnit, const utf8* pMark )
    {
        // 건수 글을 먼저 재고, 검색 칸이 그 폭을 뺀 남은 폭을 쓴다. 건수는 줄 오른쪽 끝에 붙는다.
        utf8 countText[EditorWidgetsInternal::kCountTextBytes];
        EditorWidgetsInternal::formatCountText( visible, total, pUnit, countText );
        const float32 countWidth = ImGui::CalcTextSize( countText ).x;
        const float32 spacing    = ImGui::GetStyle().ItemSpacing.x;
        const float32 avail      = ImGui::GetContentRegionAvail().x;
        const float32 fieldWidth = avail - countWidth - spacing;
        const bool    bChanged   = drawSearchField( pID, pBuffer, bufferBytes, pHint, fieldWidth > 0.0f ? EditorWidth::measured( fieldWidth ) : EditorWidth::fill(), false, pMark );
        if ( fieldWidth > 0.0f )
        {
            ImGui::SameLine( 0.0f, spacing );
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled( "%s", countText );
        }
        return bChanged;
    }

    bool EditorWidgets::drawTextField( const utf8* pLabel, string& text, EditorWidth width )
    {
        width.applyToNextItem();

        // 버퍼로 `string` 을 그대로 넘긴다. 모자라면 아래 콜백이 늘려 주므로 길이 상한이 없다. id 는 이름표 전체(`###` 뒤만 — 언어와 무관)다.
        SW_ASSERT( pLabel != nullptr ); // id 가 되는 이름표는 필수다
        const utf8* pID = pLabel;
        EditorWidgetsInternal::drawLeadingLabel( pID );
        const ScopedEditorID fieldID( pID );
        return ImGui::InputText( "##value", text.data(), text.capacity() + 1, ImGuiInputTextFlags_CallbackResize, &EditorWidgetsInternal::resizeStringCallback, &text );
    }

    bool EditorWidgets::drawCommittedText( const utf8* pID, EditorTextFieldDraft& draft, string_view current, string& outCommitted, EditorWidth width )
    {
        const uint32 fieldID = ImGui::GetID( pID );
        string&      text    = draft.prepare( fieldID, current );
        (void)drawTextField( pID, text, width );
        if ( ImGui::IsItemActivated() )
            draft.onActivated( fieldID, text );
        if ( ImGui::IsItemDeactivated() == false )
            return false;
        const bool bCommitted = ImGui::IsItemDeactivatedAfterEdit() && string_view( text ) != current;
        if ( bCommitted )
            outCommitted = text;
        draft.onDeactivated( fieldID );
        return bCommitted;
    }

    bool EditorWidgets::drawCommittedHintText( WidgetID id, const utf8* pHint, EditorTextFieldDraft& draft, string& outCommitted )
    {
        const uint32 fieldID = ImGui::GetID( id.c_str() );
        string&      text    = draft.prepare( fieldID, {} );
        (void)inputTextWithHint( id, pHint, text );
        if ( ImGui::IsItemActivated() )
            draft.onActivated( fieldID, text );
        if ( ImGui::IsItemDeactivated() == false )
            return false;
        const bool bCommitted = text.empty() == false;
        if ( bCommitted )
            outCommitted = std::move( text );
        draft.onDeactivated( fieldID );
        return bCommitted;
    }

    bool EditorWidgets::drawEditableAssetPath( const utf8* pID, EditableAssetPath& path, EditorWidth width )
    {
        (void)drawTextField( pID, path._draft, width ); // 글자마다 바뀌는 글 — 확정은 칸을 떠날 때 한 번
        if ( ImGui::IsItemDeactivatedAfterEdit() == false )
            return false;
        return path.commit( path._draft );
    }

    bool EditorWidgets::drawTextFieldMultiline( const utf8* pLabel, string& text, const uint32 lineCount, const utf8* pHint, const int32 flags )
    {
        const ImVec2 size( -1.0f, ImGui::GetTextLineHeight() * static_cast<float32>( lineCount ) + ImGui::GetStyle().FramePadding.y * 2.0f );
        SW_ASSERT( pLabel != nullptr ); // id 가 되는 이름표는 필수다
        const utf8* pID = pLabel;
        EditorWidgetsInternal::drawLeadingLabel( pID );
        const ScopedEditorID fieldID( pID );
        const bool           bChanged     = ImGui::InputTextMultiline( "##value", text.data(), text.capacity() + 1, size, static_cast<ImGuiInputTextFlags>( flags ) | ImGuiInputTextFlags_CallbackResize,
                                                                       &EditorWidgetsInternal::resizeStringCallback, &text );
        const bool           bHintApplies = StringUtil::isNullOrEmpty( pHint ) == false && text.empty();
        if ( bHintApplies && ImGui::IsItemActive() == false )
        {
            const ImVec2 hintPosition{ ImGui::GetItemRectMin().x + ImGui::GetStyle().FramePadding.x, ImGui::GetItemRectMin().y + ImGui::GetStyle().FramePadding.y };
            ImGui::GetWindowDrawList()->AddText( hintPosition, ImGui::GetColorU32( ImGuiCol_TextDisabled ), pHint );
        }
        return bChanged;
    }

    EditorWidgets::ScopedMenu EditorWidgets::beginCombo( const utf8* pLabel, const utf8* pPreview, int32 flags, const Color* pTextColor )
    {
        // 글 색은 콤보 칸에만 입힌다. 펼친 목록이 닫히기 전에 색을 빼야 해서 범위가 엇갈린다(떼어 낸 넣기 · 빼기).
        ScopedEditorStyle::Pushed textColor{};
        if ( pTextColor != nullptr )
        {
            textColor = ScopedEditorStyle::pushDetached( {
                ScopedEditorStyle::ColorValue{ ImGuiCol_Text, *pTextColor }
            } );
        }
        bool bOpen = false;
        // 숨은 id 는 그대로 쓴다(앞에 "##" 를 또 붙이면 id 가 바뀐다).
        if ( pLabel[0] == '#' && pLabel[1] == '#' )
        {
            bOpen = ImGui::BeginCombo( pLabel, pPreview, static_cast<ImGuiComboFlags>( flags ) );
        }
        else
        {
            EditorWidgetsInternal::drawLeadingLabel( pLabel );
            // 보이는 이름표를 감춘 같은 id: "##" 를 앞에 붙인다. `###` 가 있으면 ImGui 가 그 뒤만 해시하므로 언어를 바꿔도 id 가 같다.
            StringBuilder<constant::buffer::kMax128> hiddenLabel; // 이름표가 곧 id 라 자르지 않는다
            hiddenLabel.append( "##" );
            hiddenLabel.append( pLabel );
            bOpen = ImGui::BeginCombo( hiddenLabel.c_str(), pPreview, static_cast<ImGuiComboFlags>( flags ) );
        }
        ScopedEditorStyle::popDetached( textColor );
        return ScopedMenu{ bOpen, ScopedMenu::Type::Combo };
    }

    ScopedEditorTable::ScopedEditorTable( ScopedEditorTable&& other ) noexcept
        : _bOpen{ other._bOpen }
    {
        other._bOpen = SW_FALSE;
    }

    ScopedEditorTable& ScopedEditorTable::operator=( ScopedEditorTable&& other ) noexcept
    {
        if ( this != &other )
        {
            if ( _bOpen != 0 )
                ImGui::EndTable();
            _bOpen       = other._bOpen;
            other._bOpen = SW_FALSE;
        }
        return *this;
    }

    ScopedEditorTable::~ScopedEditorTable()
    {
        if ( _bOpen != 0 )
            ImGui::EndTable();
    }

    EditorWidgets::TableColumn EditorWidgets::TableColumn::stretch( const utf8* pLabel, float32 weight, int32 flags )
    {
        TableColumn column{ pLabel, flags | ImGuiTableColumnFlags_WidthStretch };
        column._stretchWeight = weight;
        return column;
    }

    EditorWidgets::TableColumn EditorWidgets::TableColumn::fixed( const utf8* pLabel, const EditorWidth& width, int32 flags )
    {
        TableColumn column{ pLabel, flags | ImGuiTableColumnFlags_WidthFixed };
        column._width = width;
        return column;
    }

    ScopedEditorTable EditorWidgets::beginHeaderTable( const utf8* pID, std::initializer_list<TableColumn> listColumn, int32 flags, const EditorSize& outerSize )
    {
        return beginHeaderTable( pID, span<const TableColumn>{ listColumn.begin(), listColumn.size() }, flags, outerSize );
    }

    ScopedEditorTable EditorWidgets::beginHeaderTable( const utf8* pID, span<const TableColumn> listColumn, int32 flags, const EditorSize& outerSize )
    {
        const bool bOpen = EditorWidgetsInternal::openTable( pID, listColumn, flags, outerSize.toImGui() );
        if ( bOpen )
        {
            if ( ( flags & ImGuiTableFlags_ScrollY ) != 0 )
                ImGui::TableSetupScrollFreeze( 0, 1 );
            ImGui::TableHeadersRow();
        }
        return ScopedEditorTable{ bOpen };
    }

    ScopedEditorTable EditorWidgets::beginTable( const utf8* pID, std::initializer_list<TableColumn> listColumn, int32 flags, const EditorSize& outerSize )
    {
        return beginTable( pID, span<const TableColumn>{ listColumn.begin(), listColumn.size() }, flags, outerSize );
    }

    ScopedEditorTable EditorWidgets::beginTable( const utf8* pID, span<const TableColumn> listColumn, int32 flags, const EditorSize& outerSize )
    {
        return ScopedEditorTable{ EditorWidgetsInternal::openTable( pID, listColumn, flags, outerSize.toImGui() ) };
    }

    ScopedEditorTable EditorWidgets::beginTable( const utf8* pID, int32 columnCount, int32 flags, const EditorSize& outerSize )
    {
        return ScopedEditorTable{ ImGui::BeginTable( pID, columnCount, static_cast<ImGuiTableFlags>( flags ), outerSize.toImGui() ) };
    }

    EditorWidgets::HintFieldResult EditorWidgets::drawHintField( const utf8* pID, utf8* pBuffer, uint32 bufferBytes, const utf8* pHint, const utf8* pMark,
                                                                 bool bSubmitOnEnter )
    {
        SW_ASSERT( pBuffer != nullptr && bufferBytes > 0 ); // 버퍼는 필수다. 없으면 조용히 건너뛰지 않고 멈춘다
        const bool bEnter = ImGui::InputTextWithHint( pID, pHint != nullptr ? pHint : "", pBuffer, bufferBytes, bSubmitOnEnter ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_None );
        return EditorWidgetsInternal::finishHintField( bEnter, bSubmitOnEnter, pMark );
    }

    EditorWidgets::HintFieldResult EditorWidgets::drawHintField( const utf8* pID, string& text, const utf8* pHint, const utf8* pMark, bool bSubmitOnEnter )
    {
        const int32 flags  = ImGuiInputTextFlags_CallbackResize | ( bSubmitOnEnter ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_None );
        const bool  bEnter = ImGui::InputTextWithHint( pID, pHint != nullptr ? pHint : "", text.data(), text.capacity() + 1, flags, &EditorWidgetsInternal::resizeStringCallback, &text );
        return EditorWidgetsInternal::finishHintField( bEnter, bSubmitOnEnter, pMark );
    }

    EditorWidgets::HintFieldResult EditorWidgets::drawAssetPathField( const utf8* pID, string& text, const utf8* pHint, const utf8* pExpectedExt, const utf8* pMark, bool bSubmitOnEnter )
    {
        drawAssetTypeIcon( text );
        HintFieldResult            result = drawHintField( pID, text, pHint, nullptr, bSubmitOnEnter );
        EditorInputGUI::DropResult drop{};
        if ( EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset }, EditorDropPhase::Delivered, pExpectedExt }, drop ) )
        {
            text                          = drop._name;
            result._bChanged              = SW_TRUE;
            result._bDeactivatedAfterEdit = true;
            result._bSubmitted            = bSubmitOnEnter;
        }
        if ( pMark != nullptr )
            EditorAutomationTags::record( pMark );
        return result;
    }

    EditorStyleTextWrap EditorWidgets::makeTooltipWrap()
    {
        return EditorStyleTextWrap{ EditorChrome::measureEm( SW_THEME_METRIC( "Layout", "TooltipWrapEm" ) ) };
    }

    void EditorWidgets::drawAssetTypeIcon( string_view assetPath )
    {
        // 칸 폭은 아이콘을 그리기 전에 잰다 — 글 항목이 부르는 쪽이 건 다음 항목 폭을 쓰고 지운다.
        const float32                            itemWidth = ImGui::CalcItemWidth();
        const EditorAssetTypeRegistration* const pType     = EditorAssetTypeRegistry::findTypeInfoForPath( assetPath );
        const utf8* const                        pTypeIcon = EditorThemeUtil::getAssetTypeIcon( pType );
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored( EditorColorUtil::toImVec4( EditorThemeUtil::getAssetTypeColor( pType ) ), "%s", pTypeIcon );
        ImGui::SameLine();
        if ( pType != nullptr )
            recordAssetTypeIcon( static_cast<uint32>( ImGui::GetFrameCount() ) ); // 빈 칸 · 모르는 종류의 파일 아이콘은 종류를 보인 것이 아니다
        // 입력 칸은 아이콘 몫을 뺀 폭이다. 아이콘보다 좁은 칸이면 빼지 않는다.
        const float32 fieldWidth = itemWidth - ImGui::CalcTextSize( pTypeIcon ).x - ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetNextItemWidth( fieldWidth > 0.0f ? fieldWidth : itemWidth );
    }

    bool EditorWidgets::wasAssetTypeIconDrawnRecently()
    {
        const uint32 frame = getAssetTypeIconFrame();
        return frame != 0 && isCurrentOrPreviousFrame( static_cast<int32>( frame ) );
    }

    bool EditorWidgets::drawAssetSlot( const utf8* pLabel, string& assetPath, const utf8* pExpectedExt )
    {
        bool              bChanged{ false };
        ImGuiLastItemData slotItem{};
        {
            const ScopedEditorID slotID( pLabel );
            if ( StringUtil::isNullOrEmpty( pLabel ) == false )
                drawPropertyRowLabel( pLabel );

            const float32 availWidth    = ImGui::GetContentRegionAvail().x;
            const float32 clearBtnWidth = EditorPx{ EditorWidgetsInternal::kClearButtonWidth }.toScreen();
            const float32 inputWidth    = ( assetPath.empty() == false ) ? ( availWidth - clearBtnWidth - EditorWidgetsInternal::kClearButtonGap ) : availWidth;

            const utf8* pDisplayPath = assetPath.empty() ? SW_LOCKEY( "EdCommon", "AssetSlotNone" ) : assetPath.c_str();
            // 단추 id 는 고정한다. 보이는 글(경로)을 id 로 쓰면 경로가 바뀔 때마다 다른 위젯이 되어 누름 · 끌어 놓기 상태가 끊긴다.
            // 긴 경로는 보이는 글만 잘라 `###` 뒤 id 를 남긴다(`makeStableLabel` 은 넘치면 멈춘다).
            // 경로 앞에 그 에셋의 종류 아이콘을 둔다(빈 슬롯은 글만) — 경로를 읽지 않아도 무슨 에셋인지 보인다.
            static constexpr utf8 kArrSlotID[] = "###assetSlot";
            utf8                  arrSlotLabel[constant::buffer::kMax256]{};
            const uint32          shownBytes = constant::buffer::kMax256 - static_cast<uint32>( SW_COUNT_OF( kArrSlotID ) - 1 ); // id 글자 수만큼 남긴다. id 를 배열로 두어 칸 수가 상수 식이다(`string_view::size()` 로 빼면 정적 분석기가 칸 수를 모른다)
            const FormatResult    shown      = assetPath.empty() ? formatstring( arrSlotLabel, shownBytes, "%#", pDisplayPath )
                                                                 : formatstring( arrSlotLabel, shownBytes, "%#  %#", EditorThemeUtil::getAssetIconForPath( assetPath ), pDisplayPath );
            formatstring( arrSlotLabel + shown.getLength(), constant::buffer::kMax256 - shown.getLength(), "%#", kArrSlotID );
            {
                // 슬롯은 입력 칸처럼 보인다 — 바탕은 테마의 입력 칸 색(언리얼 에셋 피커 칸과 같은 자리)
                const ScopedEditorStyle slotColors{
                    ScopedEditorStyle::ColorValue{       ImGuiCol_Button,        EditorColorUtil::fromImVec4( ImGui::GetStyleColorVec4( ImGuiCol_FrameBg ) )},
                    ScopedEditorStyle::ColorValue{ImGuiCol_ButtonHovered, EditorColorUtil::fromImVec4( ImGui::GetStyleColorVec4( ImGuiCol_FrameBgHovered ) )}
                };
                (void)drawButton( ButtonDesc::sizedText( arrSlotLabel, EditorSize{ EditorWidth::measured( inputWidth ), EditorHeight::inherit() } ) );
            }
            drawTooltip( SW_LOCKEY( "EdCommon", "AssetSlotDrop" ) );
            slotItem = ImGui::GetCurrentContext()->LastItemData;

            EditorInputGUI::DropResult drop{};
            if ( EditorInputGUI::acceptDrop( EditorInputGUI::DropTargetDesc{ EditorPayloadTypeSet{ EditorPayloadType::Asset }, EditorDropPhase::Delivered, pExpectedExt }, drop ) )
            {
                assetPath = drop._name;
                bChanged  = true;
            }

            if ( assetPath.empty() == false )
            {
                ImGui::SameLine();
                if ( drawButton( ButtonDesc::sizedText( SW_EDITOR_ICON( "Close" ), EditorSize{ EditorWidth::measured( clearBtnWidth ), EditorHeight::inherit() } ) ) ) // 글자 "x" 대신 닫기 아이콘
                {
                    assetPath.clear();
                    bChanged = true;
                }
                drawTooltip( SW_LOCKEY( "EdCommon", "AssetSlotClear" ) );
            }
        }
        // 이 묶음의 "마지막 항목" 은 슬롯이다(BeginMenu 가 메뉴 머리로 되돌리는 것과 같다). 지우기 단추로 두면 경로가 있을 때만 뒤의 표시 · 툴팁이 단추로 옮겨 간다.
        ImGui::GetCurrentContext()->LastItemData = slotItem;
        return bChanged;
    }

    ScopedEditorStyle EditorWidgets::pushInspectorStyle()
    {
        return ScopedEditorStyle{
            { ImGuiStyleVar_FrameRounding, EditorPx{ 1.0f } },
            { ImGuiStyleVar_FramePadding, EditorPx{ 2.0f }, EditorPx{ 2.0f } },
            { ImGuiStyleVar_WindowRounding, EditorPx{ 5.0f } }
        };
    }

    bool EditorWidgets::peekAssetDrag( string& outPath )
    {
        EditorDragPayload payload{};
        return EditorInputGUI::peekPayload( EditorPayloadTypeSet{ EditorPayloadType::Asset }, payload ) &&
               EditorDragPayload::tryGetAssetID( payload._id, outPath );
    }

    ScopedEditorChrome EditorWidgets::beginResetToDefaultGroup()
    {
        return EditorChrome::beginGroup();
    }

    bool EditorWidgets::updateListSelection( ListSelection& selection, int32 itemCount, bool bRepeat )
    {
        if ( itemCount <= 0 )
        {
            selection.select( 0 );
            return false;
        }

        selection.select( selection.get() >= itemCount ? itemCount - 1 : ( selection.get() < 0 ? 0 : selection.get() ) );

        if ( EditorInputGUI::wasEditKeyPressed( EditorEditKey::Down, bRepeat ) )
            selection.select( selection.get() + 1 < itemCount ? selection.get() + 1 : itemCount - 1 );
        if ( EditorInputGUI::wasEditKeyPressed( EditorEditKey::Up, bRepeat ) )
            selection.select( selection.get() > 0 ? selection.get() - 1 : 0 );

        return EditorInputGUI::wasEditKeyPressed( EditorEditKey::Enter, bRepeat );
    }

    ScopedEditorPopup EditorWidgets::beginCenteredModal( const utf8* pPopupID )
    {
        // 팝업이 닫혀 있으면 BeginPopupModal 이 이 위치 요청을 버린다.
        ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2{ 0.5f, 0.5f } );
        return EditorInputGUI::beginModal( pPopupID, nullptr, ImGuiWindowFlags_AlwaysAutoResize );
    }

    EditorUnsavedChoice EditorWidgets::drawUnsavedChangesModal( const utf8* pPopupID, const utf8* pMessage )
    {
        if ( StringUtil::isNullOrEmpty( pPopupID ) )
            return EditorUnsavedChoice::None;

        // 부르는 쪽이 이 모달을 그리는 동안은 늘 열려 있어야 한다 — 닫혀 있으면 연다(선택이 나오면 위젯이 닫고, 다음 프레임에 부르지 않는다).
        if ( ImGui::IsPopupOpen( pPopupID ) == false )
            EditorInputGUI::openPopup( pPopupID );
        const ScopedEditorPopup modal = beginCenteredModal( pPopupID );
        if ( modal.isOpen() == false )
            return EditorUnsavedChoice::None;

        SW_ASSERT( pMessage != nullptr ); // 무엇을 묻는지는 부르는 쪽이 현지화 글로 준다 — 고정 영어 문장으로 대신하지 않는다
        ImGui::TextUnformatted( pMessage );
        EditorUnsavedChoice choice = EditorUnsavedChoice::None;
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) )
            choice = EditorUnsavedChoice::Save;
        EditorAutomationTags::record( "unsaved.save" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdText", "DonTSave" ) } ) )
            choice = EditorUnsavedChoice::Discard;
        EditorAutomationTags::record( "unsaved.discard" );
        ImGui::SameLine();
        if ( EditorWidgets::drawButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } ) )
            choice = EditorUnsavedChoice::Cancel;
        EditorAutomationTags::record( "unsaved.cancel" );
        if ( choice != EditorUnsavedChoice::None )
            ImGui::CloseCurrentPopup();
        return choice;
    }

    optional<ConfirmDialogResult> EditorWidgets::drawConfirmCancel( const ConfirmCancelDesc& desc )
    {
        bool bConfirmPressed = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( desc._bConfirmEnabled == false );
            bConfirmPressed                        = drawButton( { EditorButtonType::Text, desc._pConfirmLabel } );
        }
        if ( desc._pConfirmMark != nullptr )
            EditorAutomationTags::record( desc._pConfirmMark );
        const bool bCancelPressed = drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Cancel" ) } );
        if ( desc._pCancelMark != nullptr )
            EditorAutomationTags::record( desc._pCancelMark );
        const bool                    bConfirmInput = bConfirmPressed || desc._bConfirmByKey;
        optional<ConfirmDialogResult> choice        = nullopt;
        if ( desc._bConfirmEnabled && bConfirmInput )
            choice = ConfirmDialogResult::Accepted;
        else if ( bCancelPressed || EditorInputGUI::wasCancelPressed() )
            choice = ConfirmDialogResult::Cancelled;
        if ( choice != nullopt )
            ImGui::CloseCurrentPopup();
        return choice;
    }

    bool EditorWidgets::isTooltipHovered()
    {
        // 막힌 항목도 띄운다(막혔을 때 까닭이 가장 필요한 글이다). `EditorInputGUI::beginItemTooltip` 과 같은 판정이다.
        return ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort );
    }

    void EditorWidgets::drawTooltip( const utf8* pText, const EditorButtonShortcut& shortcut )
    {
        EditorWidgetsInternal::drawItemTooltip( nullptr, pText, nullptr, shortcut );
    }

    void EditorWidgets::showTooltip( string_view text )
    {
        if ( text.empty() )
            return;
        if ( const ScopedEditorPopup tooltip = EditorInputGUI::beginTooltip() )
        {
            const ScopedEditorStyle wrap( makeTooltipWrap() );
            ImGui::TextUnformatted( text.data(), text.data() + text.size() );
        }
    }

    void EditorWidgets::drawHelpMarker( const utf8* pDesc )
    {
        ImGui::TextDisabled( "%s", SW_EDITOR_ICON( "Help" ) ); // 글자 "(?)" 대신 물음표 아이콘(언리얼 · 유니티의 도움말 표지)
        drawTooltip( pDesc );
    }

    bool EditorWidgets::drawToggle( const ToggleDesc& desc )
    {
        const bool bDisabled = desc._pDisabledReason != nullptr;
        bool       bChanged  = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( bDisabled );
            bChanged                               = desc._shape == EditorToggleType::Checkbox ? ImGui::Checkbox( desc._pLabel, desc._pValue ) : ImGui::RadioButton( desc._pLabel, desc._bOn );
        }
        EditorWidgetsInternal::drawItemTooltip( desc._pDisabledReason, desc._pTooltip, nullptr, desc._shortcut );
        return bChanged && bDisabled == false;
    }

    EditorWidgets::WidgetID EditorWidgets::WidgetID::fromString( const utf8* pHiddenID )
    {
        const bool bHiddenID = pHiddenID != nullptr && pHiddenID[0] == '#' && pHiddenID[1] == '#';
        if ( bHiddenID == false )
        {
            FatalFormat::reportFatalError( "Editor widget id '%#' would show its label on the right of the field - draw the label first (EditorWidgets::drawPropertyRowLabel / drawInlineLabel) and pass a '##' id",
                                           pHiddenID != nullptr ? pHiddenID : "(null)" );
        }
        return WidgetID{ pHiddenID };
    }

    bool EditorWidgets::inputInt( WidgetID id, int32* pValue, int32 step, int32 stepFast, int32 flags, const utf8* pMark )
    {
        const bool bChanged = ImGui::InputInt( id.c_str(), pValue, step, stepFast, flags );
        EditorWidgetsInternal::recordNumberFieldMark( pMark, step > 0 );
        return bChanged;
    }
    bool EditorWidgets::inputInt2( WidgetID id, int32* pArrValue, int32 flags )
    {
        return ImGui::InputInt2( id.c_str(), pArrValue, flags );
    }
    bool EditorWidgets::inputFloat( WidgetID id, float32* pValue, float32 step, float32 stepFast, const utf8* pFormat, int32 flags, const utf8* pMark )
    {
        const bool bChanged = ImGui::InputFloat( id.c_str(), pValue, step, stepFast, pFormat, flags );
        EditorWidgetsInternal::recordNumberFieldMark( pMark, step > 0.0f );
        return bChanged;
    }
    bool EditorWidgets::inputFloat2( WidgetID id, float32* pArrValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::InputFloat2( id.c_str(), pArrValue, pFormat, flags );
    }
    bool EditorWidgets::inputFloat4( WidgetID id, float32* pArrValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::InputFloat4( id.c_str(), pArrValue, pFormat, flags );
    }
    bool EditorWidgets::inputScalar( WidgetID id, int32 dataType, void* pData, const void* pStep, const void* pStepFast, const utf8* pFormat, int32 flags, const utf8* pMark )
    {
        const bool bChanged = ImGui::InputScalar( id.c_str(), dataType, pData, pStep, pStepFast, pFormat, flags );
        EditorWidgetsInternal::recordNumberFieldMark( pMark, pStep != nullptr );
        return bChanged;
    }
    bool EditorWidgets::inputScalarN( WidgetID id, int32 dataType, void* pData, int32 components, const void* pStep, const void* pStepFast, const utf8* pFormat,
                                      int32 flags )
    {
        return ImGui::InputScalarN( id.c_str(), dataType, pData, components, pStep, pStepFast, pFormat, flags );
    }
    bool EditorWidgets::inputText( WidgetID id, utf8* pBuffer, size_t bufferSize, int32 flags, InputTextCallback pfnCallback, void* pUserData )
    {
        return ImGui::InputText( id.c_str(), pBuffer, bufferSize, flags, pfnCallback, pUserData );
    }
    bool EditorWidgets::inputText( WidgetID id, string& text, int32 flags )
    {
        return ImGui::InputText( id.c_str(), text.data(), text.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, &EditorWidgetsInternal::resizeStringCallback, &text );
    }
    bool EditorWidgets::inputTextMultiline( WidgetID id, string& text, const EditorSize& size, int32 flags )
    {
        return ImGui::InputTextMultiline( id.c_str(), text.data(), text.capacity() + 1, size.toImGui(), flags | ImGuiInputTextFlags_CallbackResize,
                                          &EditorWidgetsInternal::resizeStringCallback, &text );
    }
    bool EditorWidgets::inputTextWithHint( WidgetID id, const utf8* pHint, utf8* pBuffer, size_t bufferSize, int32 flags, InputTextCallback pfnCallback,
                                           void* pUserData )
    {
        return ImGui::InputTextWithHint( id.c_str(), pHint, pBuffer, bufferSize, flags, pfnCallback, pUserData );
    }
    bool EditorWidgets::inputTextWithHint( WidgetID id, const utf8* pHint, string& text, int32 flags )
    {
        return ImGui::InputTextWithHint( id.c_str(), pHint, text.data(), text.capacity() + 1, flags | ImGuiInputTextFlags_CallbackResize, &EditorWidgetsInternal::resizeStringCallback,
                                         &text );
    }
    bool EditorWidgets::drawFloatsRow( const utf8* pLabel, WidgetID id, float32 ( &inoutArrValue )[4], uint32 count, bool bColor, float32 minValue, float32 maxValue )
    {
        constexpr float32 kDragSpeed = 0.01f;
        if ( bColor )
        {
            Color color{ inoutArrValue[0], inoutArrValue[1], inoutArrValue[2], inoutArrValue[3] };
            if ( EditorWidgetsInternal::drawColorEdit( pLabel, color ) == false )
                return false;
            inoutArrValue[0] = color._r;
            inoutArrValue[1] = color._g;
            inoutArrValue[2] = color._b;
            inoutArrValue[3] = color._a;
            return true;
        }
        drawPropertyRowLabel( pLabel );
        switch ( count )
        {
            case 1:
                return minValue < maxValue ? sliderFloat( id, &inoutArrValue[0], minValue, maxValue ) : dragFloat( id, &inoutArrValue[0], kDragSpeed );
            case 2:
                return dragFloat2( id, inoutArrValue, kDragSpeed );
            case 3:
                return dragFloat3( id, inoutArrValue, kDragSpeed );
            default:
                return dragFloat4( id, inoutArrValue, kDragSpeed );
        }
    }
    bool EditorWidgets::drawNameSaveRow( WidgetID id, const utf8* pHint, string& inoutName )
    {
        inputTextWithHint( id, pHint, inoutName );
        return drawInlineButton( { EditorButtonType::Text, SW_LOCKEY( "EdVerb", "Save" ) } ) && inoutName.empty() == false;
    }
    bool EditorWidgets::dragFloat( WidgetID id, float32* pValue, float32 speed, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragFloat( id.c_str(), pValue, speed, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::dragDuration( WidgetID id, Duration& value, Duration minDuration, Duration maxDuration, const utf8* pFormat )
    {
        constexpr float32 kDragSpeed = 0.01f;
        const float64     minSeconds = minDuration.toSeconds();
        const float64     maxSeconds = maxDuration.toSeconds();
        const bool        bRange     = maxSeconds > minSeconds;
        float64           seconds    = value.toSeconds();
        if ( ImGui::DragScalar( id.c_str(), ImGuiDataType_Double, &seconds, kDragSpeed, bRange ? &minSeconds : nullptr, bRange ? &maxSeconds : nullptr, pFormat,
                                bRange ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None ) == false )
            return false;
        value = Duration::fromSeconds( seconds );
        return true;
    }
    bool EditorWidgets::dragOptionalDuration( WidgetID id, optional<Duration>& value, Duration minDuration, Duration maxDuration, const utf8* pUnsetText )
    {
        const ScopedEditorID idScope( id.c_str() );
        bool                 bSet     = value.has_value();
        bool                 bChanged = drawToggle( { EditorToggleType::Checkbox, "##set", &bSet } );
        if ( bChanged )
        {
            if ( bSet )
                value = minDuration;
            else
                value.reset();
        }
        ImGui::SameLine();
        if ( value.has_value() == false )
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled( "%s", pUnsetText );
            return bChanged;
        }
        ImGui::SetNextItemWidth( -FLT_MIN );
        return dragDuration( SW_WIDGET_ID( "##value" ), *value, minDuration, maxDuration, "%.2f s" ) || bChanged;
    }
    bool EditorWidgets::dragFloat2( WidgetID id, float32* pArrValue, float32 speed, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragFloat2( id.c_str(), pArrValue, speed, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::dragFloat3( WidgetID id, float32* pArrValue, float32 speed, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragFloat3( id.c_str(), pArrValue, speed, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::dragFloat4( WidgetID id, float32* pArrValue, float32 speed, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragFloat4( id.c_str(), pArrValue, speed, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::dragInt( WidgetID id, int32* pValue, float32 speed, int32 minValue, int32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragInt( id.c_str(), pValue, speed, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::dragScalar( WidgetID id, int32 dataType, void* pData, float32 speed, const void* pMin, const void* pMax, const utf8* pFormat, int32 flags )
    {
        return ImGui::DragScalar( id.c_str(), dataType, pData, speed, pMin, pMax, pFormat, flags );
    }
    bool EditorWidgets::dragScalarN( WidgetID id, int32 dataType, void* pData, int32 components, float32 speed, const void* pMin, const void* pMax,
                                     const utf8* pFormat, int32 flags )
    {
        return ImGui::DragScalarN( id.c_str(), dataType, pData, components, speed, pMin, pMax, pFormat, flags );
    }
    bool EditorWidgets::sliderFloat( WidgetID id, float32* pValue, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::SliderFloat( id.c_str(), pValue, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::sliderInt( WidgetID id, int32* pValue, int32 minValue, int32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::SliderInt( id.c_str(), pValue, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::sliderScalar( WidgetID id, int32 dataType, void* pData, const void* pMin, const void* pMax, const utf8* pFormat, int32 flags )
    {
        return ImGui::SliderScalar( id.c_str(), dataType, pData, pMin, pMax, pFormat, flags );
    }
    bool EditorWidgets::vSliderFloat( WidgetID id, const EditorSize& size, float32* pValue, float32 minValue, float32 maxValue, const utf8* pFormat, int32 flags )
    {
        return ImGui::VSliderFloat( id.c_str(), size.toImGui(), pValue, minValue, maxValue, pFormat, flags );
    }
    bool EditorWidgets::combo( WidgetID id, int32* pCurrent, const utf8* const* arrItem, int32 itemCount, int32 popupMaxHeightInItems )
    {
        return ImGui::Combo( id.c_str(), pCurrent, arrItem, itemCount, popupMaxHeightInItems );
    }
    bool EditorWidgets::combo( WidgetID id, int32* pCurrent, const utf8* pItemsSeparatedByZeros, int32 popupMaxHeightInItems )
    {
        return ImGui::Combo( id.c_str(), pCurrent, pItemsSeparatedByZeros, popupMaxHeightInItems );
    }
    bool EditorWidgets::comboEnum( WidgetID id, const EnumInfo* pInfo, int64& inoutValue )
    {
        if ( pInfo == nullptr || pInfo->_listEnumerator.empty() )
        {
            ImGui::TextDisabled( "%s", "<enum has no ENUM() registration>" ); // 정수 칸으로 대신 고치면 표에 없는 값이 들어간다
            return false;
        }
        const ScopedMenu combo = beginCombo( id.c_str(), findEnumLabel( pInfo, inoutValue ) );
        if ( combo.isOpen() == false )
            return false;
        bool bChanged = false;
        for ( const EnumInfo::EnumeratorInfo& enumerator : pInfo->_listEnumerator )
        {
            if ( pInfo->findEnumeratorEditorMetadata( enumerator._name )._bHidden != SW_FALSE )
                continue;
            const bool bSelected = enumerator._value == inoutValue;
            if ( drawSelectable( { findEnumLabel( pInfo, enumerator._value ), bSelected } ) )
            {
                inoutValue = enumerator._value;
                bChanged   = true;
            }
            drawTooltip( EditorDataLocalization::findEnumTooltip( pInfo, enumerator._value ) );
            if ( bSelected )
                ImGui::SetItemDefaultFocus();
        }
        return bChanged;
    }
    const utf8* EditorWidgets::findEnumLabel( const EnumInfo* pInfo, int64 value )
    {
        const utf8* pName = pInfo != nullptr ? pInfo->getCStringByValue( value ) : nullptr;
        if ( pName == nullptr )
            return EnumNameCache::kUnknownName;
        // 인스펙터 행(`PropertyGridViewModel::appendValueRow`)과 같은 규칙이다. 두 곳의 선택지 이름이 갈리면 같은 값이 패널마다 다른 글로 보인다.
        return EnumNameCache::findEnumValueEditorMetadata( pInfo, value )._displayName.empty() ? pName : LocalizedText::findEnum( pInfo, value );
    }
    bool EditorWidgets::colorEdit3( WidgetID id, float32* pArrColor, int32 flags )
    {
        return ImGui::ColorEdit3( id.c_str(), pArrColor, flags );
    }
    bool EditorWidgets::colorEdit4( WidgetID id, float32* pArrColor, int32 flags )
    {
        return ImGui::ColorEdit4( id.c_str(), pArrColor, flags );
    }
    EditorWidgets::ScopedMenu EditorWidgets::beginListBox( WidgetID id, const EditorSize& size )
    {
        return ScopedMenu{ ImGui::BeginListBox( id.c_str(), size.toImGui() ), ScopedMenu::Type::ListBox };
    }

    void EditorWidgets::progressBar( float32 fraction, const EditorSize& size, const utf8* pOverlay )
    {
        ImGui::ProgressBar( fraction, size.toImGui(), pOverlay );
    }
    void EditorWidgets::plotLines( const utf8* pLabel, const float32* pValues, int32 count, int32 offset, const utf8* pOverlay, float32 minValue, float32 maxValue,
                                   const EditorSize& size )
    {
        ImGui::PlotLines( pLabel, pValues, count, offset, pOverlay, minValue, maxValue, size.toImGui() );
    }
    void EditorWidgets::plotHistogram( const utf8* pLabel, const float32* pValues, int32 count, int32 offset, const utf8* pOverlay, float32 minValue, float32 maxValue,
                                       const EditorSize& size )
    {
        ImGui::PlotHistogram( pLabel, pValues, count, offset, pOverlay, minValue, maxValue, size.toImGui() );
    }
    void EditorWidgets::dummy( const EditorSize& size )
    {
        ImGui::Dummy( size.toImGui() );
    }
    bool EditorWidgets::invisibleButton( const utf8* pID, const EditorSize& size, int32 flags )
    {
        return ImGui::InvisibleButton( pID, size.toImGui(), static_cast<ImGuiButtonFlags>( flags ) );
    }
    void EditorWidgets::image( const void* pTextureID, const EditorSize& size )
    {
        ImGui::Image( reinterpret_cast<ImTextureID>( pTextureID ), size.toImGui() );
    }
    void EditorWidgets::image( const void* pTextureID, const EditorSize& size, const float4& uvRect )
    {
        ImGui::Image( reinterpret_cast<ImTextureID>( pTextureID ), size.toImGui(), ImVec2{ uvRect._x, uvRect._y }, ImVec2{ uvRect._x + uvRect._z, uvRect._y + uvRect._w } );
    }

    bool EditorWidgets::drawSelectable( const SelectableDesc& desc )
    {
        const bool           bDisabled = desc._pDisabledReason != nullptr;
        ImGuiSelectableFlags flags     = bDisabled ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None;
        if ( EnumUtil::hasFlag( desc._flags, EditorSelectableFlags::SpanAllColumns ) )
            flags |= ImGuiSelectableFlags_SpanAllColumns;
        if ( EnumUtil::hasFlag( desc._flags, EditorSelectableFlags::AllowDoubleClick ) )
            flags |= ImGuiSelectableFlags_AllowDoubleClick;
        if ( EnumUtil::hasFlag( desc._flags, EditorSelectableFlags::AllowOverlap ) )
            flags |= ImGuiSelectableFlags_AllowOverlap;
        const bool bPressed = ImGui::Selectable( desc._pLabel, desc._bSelected, flags, ImVec2{ desc._width.toImGui(), 0.0f } );
        EditorWidgetsInternal::drawItemTooltip( desc._pDisabledReason, nullptr, nullptr, desc._shortcut );
        return bPressed && bDisabled == false;
    }

    bool EditorWidgets::drawMenuItem( const MenuItemDesc& desc )
    {
        const bool   bDisabled     = desc._pDisabledReason != nullptr;
        const string shortcutLabel = desc._shortcut.makeLabel();
        const bool   bPressed      = ImGui::MenuItem( desc._pLabel, shortcutLabel.empty() ? nullptr : shortcutLabel.c_str(), desc._bChecked, bDisabled == false );
        // 단축키는 메뉴 오른쪽 칸에 이미 보이므로 툴팁은 까닭만 띄운다.
        EditorWidgetsInternal::drawItemTooltip( desc._pDisabledReason, nullptr, nullptr, EditorButtonShortcut{} );
        return bPressed && bDisabled == false;
    }

    ScopedEditorTreeNode::ScopedEditorTreeNode( ScopedEditorTreeNode&& other ) noexcept
        : _bOpen{ other._bOpen }
        , _bPushed{ other._bPushed }
        , _bPopID{ other._bPopID }
    {
        other._bPushed = SW_FALSE;
        other._bPopID  = SW_FALSE;
    }

    ScopedEditorTreeNode& ScopedEditorTreeNode::operator=( ScopedEditorTreeNode&& other ) noexcept
    {
        if ( this != &other )
        {
            if ( _bPushed != 0 )
                ImGui::TreePop();
            if ( _bPopID != 0 )
                ImGui::PopID();
            _bOpen         = other._bOpen;
            _bPushed       = other._bPushed;
            _bPopID        = other._bPopID;
            other._bPushed = SW_FALSE;
            other._bPopID  = SW_FALSE;
        }
        return *this;
    }

    ScopedEditorTreeNode::~ScopedEditorTreeNode()
    {
        if ( _bPushed != 0 )
            ImGui::TreePop();
        if ( _bPopID != 0 )
            ImGui::PopID();
    }

    ScopedEditorTreeNode EditorWidgets::drawTreeNode( const TreeNodeDesc& desc )
    {
        ImGuiTreeNodeFlags flags = desc._shape == EditorTreeNodeType::Header ? ImGuiTreeNodeFlags_CollapsingHeader : ImGuiTreeNodeFlags_None;
        if ( EnumUtil::hasFlag( desc._flags, EditorTreeNodeFlags::DefaultOpen ) )
            flags |= ImGuiTreeNodeFlags_DefaultOpen;
        if ( EnumUtil::hasFlag( desc._flags, EditorTreeNodeFlags::OpenOnArrow ) )
            flags |= ImGuiTreeNodeFlags_OpenOnArrow;
        if ( EnumUtil::hasFlag( desc._flags, EditorTreeNodeFlags::SpanAvailWidth ) )
            flags |= ImGuiTreeNodeFlags_SpanAvailWidth;
        if ( EnumUtil::hasFlag( desc._flags, EditorTreeNodeFlags::SpanFullWidth ) )
            flags |= ImGuiTreeNodeFlags_SpanFullWidth;
        if ( EnumUtil::hasFlag( desc._flags, EditorTreeNodeFlags::NoPushOnOpen ) )
            flags |= ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if ( desc._bSelected )
            flags |= ImGuiTreeNodeFlags_Selected;
        if ( desc._bLeaf )
            flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

        bool bOpen = false;
        {
            const ScopedEditorChrome disabledScope = EditorChrome::beginDisabled( desc._pDisabledReason != nullptr );
            if ( desc._setOpen.has_value() )
                ImGui::SetNextItemOpen( *desc._setOpen, ImGuiCond_Always );
            // CollapsingHeader( label, flags ) 는 TreeNodeEx( label, flags | CollapsingHeader ) 와 같은 id · 동작이다.
            bOpen = desc._pID != nullptr ? ImGui::TreeNodeEx( desc._pID, flags, "%s", desc._pLabel ) : ImGui::TreeNodeEx( desc._pLabel, flags );
        }
        EditorWidgetsInternal::drawItemTooltip( desc._pDisabledReason, desc._pTooltip, nullptr, EditorButtonShortcut{} );
        return ScopedEditorTreeNode{ bOpen, bOpen && ( flags & ImGuiTreeNodeFlags_NoTreePushOnOpen ) == 0 };
    }

    ScopedEditorTreeNode EditorWidgets::pushHiddenTreeNode( const utf8* pLabel )
    {
        ImGui::TreePushOverrideID( ImGui::GetID( pLabel ) );
        return ScopedEditorTreeNode{ true, true };
    }

    EditorWidgets::ScopedMenu::~ScopedMenu()
    {
        if ( _bOpen == 0 )
            return;
        switch ( _type )
        {
            case Type::Menu:
                ImGui::EndMenu();
                break;
            case Type::MainMenuBar:
                ImGui::EndMainMenuBar();
                break;
            case Type::Combo:
                ImGui::EndCombo();
                break;
            case Type::ListBox:
                ImGui::EndListBox();
                break;
        }
    }

    EditorWidgets::ScopedMenu EditorWidgets::beginMainMenuBar()
    {
        return ScopedMenu{ ImGui::BeginMainMenuBar(), ScopedMenu::Type::MainMenuBar };
    }

    EditorWidgets::ScopedMenu EditorWidgets::beginMenu( const utf8* pLabel, const utf8* pDisabledReason )
    {
        const bool bOpen = ImGui::BeginMenu( pLabel, pDisabledReason == nullptr );
        EditorWidgetsInternal::drawItemTooltip( pDisabledReason, nullptr, nullptr, EditorButtonShortcut{} );
        return ScopedMenu{ bOpen, ScopedMenu::Type::Menu };
    }

    ScopedEditorID::ScopedEditorID( int32 id )
        : _bPushed{ SW_TRUE }
    {
        ImGui::PushID( id );
    }

    ScopedEditorID::ScopedEditorID( uint64 id )
        : _bPushed{ SW_TRUE }
    {
        EditorWidgetsInternal::pushID64( id );
    }

    ScopedEditorID::ScopedEditorID( const void* pID )
        : _bPushed{ SW_TRUE }
    {
        ImGui::PushID( pID );
    }

    ScopedEditorID::ScopedEditorID( const utf8* pID )
        : _bPushed{ SW_TRUE }
    {
        ImGui::PushID( pID );
    }

    ScopedEditorID::ScopedEditorID( const utf8* pBegin, const utf8* pEnd )
        : _bPushed{ SW_TRUE }
    {
        ImGui::PushID( pBegin, pEnd );
    }

    ScopedEditorID::ScopedEditorID( ScopedEditorID&& other ) noexcept
        : _bPushed{ other._bPushed }
    {
        other._bPushed = SW_FALSE;
    }

    ScopedEditorID::~ScopedEditorID()
    {
        if ( _bPushed != 0 )
            ImGui::PopID();
    }

    ScopedEditorChild::~ScopedEditorChild()
    {
        ImGui::EndChild(); // 보이지 않아도 부른다(ImGui 규칙)
    }

    ScopedEditorChild EditorWidgets::beginChild( const utf8* pID, const EditorSize& size, int32 childFlags, int32 windowFlags )
    {
        return ScopedEditorChild{ ImGui::BeginChild( pID, size.toImGui(), childFlags, windowFlags ) };
    }

    EditorWidgets::ScopedTab::~ScopedTab()
    {
        if ( _bOpen == 0 )
            return;
        if ( _bItem != 0 )
            ImGui::EndTabItem();
        else
            ImGui::EndTabBar();
    }

    EditorWidgets::ScopedTab EditorWidgets::beginTabBar( const utf8* pID, int32 flags )
    {
        return ScopedTab{ ImGui::BeginTabBar( pID, flags ), false };
    }

    EditorWidgets::ScopedTab EditorWidgets::beginTabItem( const utf8* pLabel, int32 flags )
    {
        return ScopedTab{ ImGui::BeginTabItem( pLabel, nullptr, flags ), true };
    }

    ScopedEditorStyle::ScopedEditorStyle( std::initializer_list<ColorValue> listColor )
    {
        for ( const ColorValue& color : listColor )
        {
            push( color );
        }
    }

    ScopedEditorStyle::ScopedEditorStyle( std::initializer_list<EditorStyleVar> listVar )
    {
        for ( const EditorStyleVar& var : listVar )
        {
            push( var );
        }
    }

    ScopedEditorStyle::ScopedEditorStyle( std::initializer_list<ColorValue> listColor, std::initializer_list<EditorStyleVar> listVar )
        : ScopedEditorStyle( listColor )
    {
        for ( const EditorStyleVar& var : listVar )
        {
            push( var );
        }
    }

    ScopedEditorStyle::ScopedEditorStyle( const EditorStyleFont& font )
    {
        push( font );
    }

    ScopedEditorStyle::ScopedEditorStyle( const EditorStyleTextWrap& wrap )
    {
        push( wrap );
    }

    ScopedEditorStyle::~ScopedEditorStyle()
    {
        for ( uint8 index = 0; index < _wrapCount; ++index )
        {
            ImGui::PopTextWrapPos();
        }
        for ( uint8 index = 0; index < _fontCount; ++index )
        {
            ImGui::PopFont();
        }
        popDetached( Pushed{ _colorCount, _varCount } );
    }

    void ScopedEditorStyle::push( const EditorStyleFont& font )
    {
        ImGui::PushFont( font._pFont, font._size );
        ++_fontCount;
    }

    void ScopedEditorStyle::push( const EditorStyleTextWrap& wrap )
    {
        ImGui::PushTextWrapPos( wrap._wrapPositionX );
        ++_wrapCount;
    }

    ScopedEditorStyle::Pushed ScopedEditorStyle::pushDetached( std::initializer_list<ColorValue> listColor, std::initializer_list<EditorStyleVar> listVar )
    {
        ScopedEditorStyle scope( listColor, listVar );
        return scope.detach();
    }

    ScopedEditorStyle::Pushed ScopedEditorStyle::detach()
    {
        SW_ASSERT( _fontCount == 0 && _wrapCount == 0 ); // `Pushed` 는 색 · 값 개수만 든다
        const Pushed pushed{ _colorCount, _varCount };
        _colorCount = 0; // 범위가 사라져도 되돌리지 않는다 — 짝 함수가 `popDetached` 로 되돌린다
        _varCount   = 0;
        return pushed;
    }

    void ScopedEditorStyle::popDetached( const Pushed& pushed )
    {
        if ( pushed._varCount != 0 )
            ImGui::PopStyleVar( pushed._varCount );
        if ( pushed._colorCount != 0 )
            ImGui::PopStyleColor( pushed._colorCount );
    }

    void ScopedEditorStyle::push( const ColorValue& color )
    {
        ImGui::PushStyleColor( color._index, EditorColorUtil::toImVec4( color._color ) );
        ++_colorCount;
    }

    void ScopedEditorStyle::push( const EditorStyleVar& var )
    {
        if ( var._bVec2 != 0 )
            ImGui::PushStyleVar( var._index, ImVec2{ var._x, var._y } );
        else
            ImGui::PushStyleVar( var._index, var._x );
        ++_varCount;
    }

    // 0건 안내 기록 — `EditorWidgetStateSubsystem` 이 든다
    void EditorWidgets::recordNoSearchResultHint( uint32 filteredFrame )
    {
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().recordFilteredHint( filteredFrame );
    }

    uint32 EditorWidgets::getFilteredNoResultHintFrame()
    {
        return EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().getFilteredHintFrame();
    }

    void EditorWidgets::recordEmptyStateIcon( uint32 windowID, uint32 frame )
    {
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().recordEmptyStateIcon( windowID, frame );
    }

    uint32 EditorWidgets::getEmptyStateIconFrame( uint32 windowID )
    {
        return EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().findEmptyStateIconFrame( windowID );
    }

    void EditorWidgets::recordAssetTypeIcon( uint32 frame )
    {
        EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().recordAssetTypeIcon( frame );
    }

    uint32 EditorWidgets::getAssetTypeIconFrame()
    {
        return EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().getAssetTypeIconFrame();
    }

    const string& EditorWidgets::findNoSearchResultText( string_view filter )
    {
        // 필터를 서식 인자로 넘긴다. 그래서 검색어에 '{' · '%' 가 들어와도 서식으로 해석되지 않는다.
        return EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().getSearchHintRecord().editText().getOrCreateByText( filter, [filter]
        { return SW_LOCKEYFORMAT( "EdCommon", "NoMatchesForFilter", TextArgumentList().addText( "filter", filter ) ); } );
    }
} // namespace sw::editor
