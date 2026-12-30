/**
 * @file FloatCurvePropertyDrawer.cpp
 * @brief `FloatCurve` 프로퍼티의 그리기 확장입니다 — 줄에는 미리보기, 누르면 팝업 편집기(`EditorCurveEditorState`).
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Input/EditorInputGUI.h"
#include "Editor/Shell/Widget/EditorCurveEditorState.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Data/Curve/FloatCurve.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include <imgui.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kCurvePopupColumns = 85.0f;
        constexpr float32 kCurvePopupLines   = 19.0f;

        /**
         * @class FloatCurvePropertyDrawer
         * @brief 편집기는 작업 사본을 고치고, 마칠 때(끌기를 놓음 · 메뉴 동작) 한 번 값에 입힌다 — 되돌리기 한 줄(모델의 `setPropertyText`).
         * @details 값은 값 행의 글(`_valueText`)로 받아 곡선으로 읽는다(글이 바뀐 때만 다시 읽는다). 열린 팝업은 하나뿐이라 상태도 하나입니다.
         *          끄는 중이 아니면 프레임마다 값에서 사본을 다시 떠서 Undo · 다른 편집이 바로 보입니다.
         */
        class FloatCurvePropertyDrawer final : public IPropertyDrawer
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                const FloatCurve* pCurve = readCurve( row, ImGui::GetID( "##curvePreview" ) );
                if ( pCurve == nullptr )
                    return false;
                if ( EditorCurveEditorState::drawPreview( "##curvePreview", *pCurve, EditorHeight::measured( ImGui::GetFrameHeight() * 2.0f ) ) )
                {
                    _state                = EditorCurveEditorState{};
                    _state._working       = *pCurve;
                    const ImGuiID popupID = ImGui::GetID( "CurveEditor" );
                    _openPopupID          = popupID;
                    EditorInputGUI::openPopup( "CurveEditor" ); // 같은 id(위의 GetID 와 같은 이름)
                }
                EditorAutomationTags::recordFormat( "inspector.curve.%#", row._propName.c_str() );

                const ImGuiID popupID = ImGui::GetID( "CurveEditor" );
                // 창 가운데에 연다 — 인스펙터는 오른쪽 끝이라 누른 위치에 열면 편집기가 창 밖으로 나간다.
                ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2{ 0.5f, 0.5f } );
                EditorChrome::setNextWindowExtent( EditorTextExtent::ofText( kCurvePopupColumns, kCurvePopupLines ), EditorSizeCond::Appearing );
                const ScopedEditorPopup popup = EditorInputGUI::beginSizedPopup( "CurveEditor", ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar );
                if ( popup.isOpen() == false )
                    return true;
                if ( popupID != _openPopupID )
                {
                    _state          = EditorCurveEditorState{};
                    _state._working = *pCurve;
                    _openPopupID    = popupID;
                }
                ImGui::TextUnformatted( row._propName.c_str() );
                // 끄는 중 · 필드 입력 중이 아니면 값에서 다시 뜬다(Undo · 다른 곳의 편집이 편집기에 보인다).
                if ( _state._drag == EditorCurveDrag::None && ImGui::IsAnyItemActive() == false )
                    _state._working = *pCurve;
                if ( EditorCurveEditorState::drawEditor( _state, "inspector.curveEditor" ) )
                {
                    const string text = ValueSerializer::formatValueText( ValueAddress{ &_state._working }, row._typeName, SerializeContext::getDefault( SerializePurpose::Authoring ) );
                    model.setPropertyText( row._rowID, text, "Edit Curve" );
                }
                return true;
            }

        private:
            /**
             * @brief 행 @p rowKey(미리보기 위젯 id)의 값 글을 곡선으로 읽습니다. 그 행이 지난번과 같은 글이면 다시 읽지 않습니다. 읽지 못하면 nullptr 입니다.
             * @details 드로어는 형식마다 하나라 곡선 행이 여럿이면 행마다 칸을 둔다. 칸 하나를 나눠 쓰면 행이 번갈아 덮어 프레임마다 모든 행을 다시 읽는다.
             */
            const FloatCurve* readCurve( const PropertyValueRow& row, ImGuiID rowKey )
            {
                const auto itFound = _mapCurve.find( rowKey );
                if ( itFound != _mapCurve.end() && itFound->second._text == row._valueText )
                    return &itFound->second._curve;
                FloatCurve curve{};
                if ( ValueSerializer::parseTextValue( MutableValueAddress{ &curve }, row._typeName, row._valueText, SerializeContext::getDefault( SerializePurpose::Authoring ) ) == false )
                    return nullptr;
                // shortcut: 한도를 넘으면 통째로 비운다(지금 보이는 행은 한 번씩 다시 읽는다). 곡선 행이 수백 개인 타입이 나오면 오래 안 그린 행부터 뺀다.
                if ( _mapCurve.size() >= kMaxCachedRowCount )
                    _mapCurve.clear();
                CurveCache& cache = _mapCurve[rowKey];
                cache._curve      = std::move( curve );
                cache._text       = row._valueText;
                return &cache._curve;
            }

        private:
            /** @brief 한 행이 읽은 곡선과 그 값 글입니다. */
            struct CurveCache
            {
                FloatCurve _curve{}; ///< 값 행 글을 읽은 곡선(미리보기 · 편집기의 바탕)
                string     _text{};  ///< `_curve` 를 읽은 값 글
            };
            static constexpr size_t kMaxCachedRowCount = 256;

            EditorCurveEditorState             _state{};
            unordered_map<ImGuiID, CurveCache> _mapCurve{}; ///< 미리보기 위젯 id → 그 행이 읽은 곡선
            ImGuiID                            _openPopupID{ 0 };
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorPropertyDrawerRegistration, FloatCurve, { "FloatCurve", 0 }, &EditorExtensionRegistration::makeExtension<FloatCurvePropertyDrawer> );
} // namespace sw::editor
