/**
 * @file ObjectiveMarkerComponent.h
 * @brief 목표 마커입니다. 화면 마커(WidgetComponent Screen)에 이름과 거리(m)를 띄우고, 화면 밖이면 가장자리에 붙여 목표 쪽을 가리키는 막대를 돌립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"

#include "Engine/UI/World/WidgetComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BorderPanel;
    class TextWidget;

    /**
     * @class ObjectiveMarkerComponent
     * @brief 퀘스트 목표나 웨이포인트 오브젝트에 붙이는 화면 마커입니다. 언리얼과 유니티 게임들이 직접 만드는 목표 표시이며, Lyra 에는 없습니다.
     * @details 늘 보인다(웨이포인트). 퀘스트 목표가 열린 동안만 보이려면 게임플레이 층의 `QuestObjectiveMarkerComponent` 를 쓴다(UI 층은 퀘스트를 모른다).
     *          내용은 UI 문서다(문서 칸, 없으면 엔진 문서 `EngineDefaultAssets::_uiObjectiveMarker`) — 방향 막대 `Arrow`, 이름 `Label`, 거리 `Distance` 를 갖춰야 한다. 매 프레임 마커를 놓은 뒤(`onMarkerPlaced`) 거리 글을 쓰고,
     *          가장자리에 붙었으면 막대를 `WidgetMarkerPlacement::_edgeAngle` 로 돌려 보입니다(화면 안이면 숨긴다).
     */
    REFLECT( Category = "UI", DisplayName = "Objective Marker", Tooltip = "Screen marker with a name, the distance and an edge arrow when the objective is off screen" )
    class SW_GAME_API ObjectiveMarkerComponent : public WidgetComponent
    {
    public:
        REFLECT_BODY();

        explicit ObjectiveMarkerComponent( GameObject& owner );
        ~ObjectiveMarkerComponent() override;

        /** @brief 이름을 바꿉니다. 문서가 이미 섰으면 다음 배치 때 이름 글 위젯도 바꾼다. */
        void          setLabel( string_view label );
        const string& getLabel() const { return _label; }
        /** @brief 방향 막대 색을 바꿉니다. 문서가 이미 섰으면 다음 배치 때 막대도 바꾼다. */
        void setArrowColor( const SRGBColor& color );

    protected:
        string_view getDefaultDocument( const EngineDefaultAssets& documents ) const override;
        /** @brief 이름 글과 막대의 색 · 크기, 글자 크기를 문서의 위젯에 옮깁니다. */
        FUNCTION( DevOnly )
        [[nodiscard]] bool onDocumentCreated( Widget& content ) override;
        void               onMarkerPlaced( Widget& marker, const WidgetMarkerPlacement& placement ) override;
        /** @brief 거리 글과 방향 막대를 놓인 자리로 쓰므로 투영은 CPU 가 한다(`WidgetComponent::needsMarkerPlacement`). */
        bool needsMarkerPlacement() const override;

    private:
        /** @brief 막대 색과 이름 글을 문서의 위젯에 옮깁니다. */
        void applyStyle( BorderPanel& arrow, TextWidget& label ) const;

    private:
        PROPERTY( Category = "Objective", DisplayName = "Label", Meta = "Localizable", Tooltip = "Objective name or localization key shown above the distance" )
        string _label{};
        PROPERTY( Required, Category = "Style", DisplayName = "Arrow Color", Tooltip = "Color of the arrow under the label" )
        SRGBColor _arrowColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Style", DisplayName = "Arrow Size", Tooltip = "Width and length of the arrow in UI units", Min = 0.0 )
        float2 _arrowSize{ 6.0f, 20.0f };
        PROPERTY( Category = "Style", DisplayName = "Font Size", Tooltip = "Font size of the label and the distance", Min = 1.0 )
        float32  _fontSize{ 16.0f };
        WidgetID _arrowWidget;    ///< 방향 막대(`onDocumentCreated` 가 찾는다)
        WidgetID _distanceWidget; ///< 거리 글
        WidgetID _labelWidget;    ///< 이름 글
        PROPERTY( Transient )
        int32 _shownMeters; ///< 마지막으로 쓴 거리(m). 같으면 글을 다시 쓰지 않는다
        PROPERTY( Transient )
        uint8 _bStyleDirty : 1; ///< 문서가 선 뒤에 이름 · 색을 바꿨다. 화면 마커는 이름을 지우므로 id 로 찾아 옮긴다
    };
} // namespace sw
