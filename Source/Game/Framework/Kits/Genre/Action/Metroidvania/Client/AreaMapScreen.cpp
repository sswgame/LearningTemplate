#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/BorderPanel.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Client/AreaMapDesc.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    namespace
    {
        /**
         * @class AreaMapScreen
         * @brief 문서의 `Map` 패널에 방과 표시를 짓는 화면입니다(`AreaMapDesc::open` 이 연다). `Map` 의 슬롯은 크기를 고정해야 합니다(`_widthOverride` · `_heightOverride`). 문서의 `Close` 는 기반이 닫는다.
         */
        class AreaMapScreen : public UIScreen
        {
        public:
            static constexpr const utf8* kMapName = "Map";

            AreaMapScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
            ~AreaMapScreen() override;
        };

        struct AreaMapScreenInternal
        {
            static constexpr const utf8* kMarkerClass = "areamarker";

            static const utf8* getRoomClass( AreaMapRoomState state )
            {
                switch ( state )
                {
                    case AreaMapRoomState::Discovered:
                    {
                        return "area";
                    }
                    case AreaMapRoomState::Visited:
                    {
                        return "area visited";
                    }
                    case AreaMapRoomState::Current:
                    {
                        return "area current";
                    }
                }
                return ""; // 열거자를 모두 다뤘다
            }

            /** @brief 패널 가운데 기준의 사각형에 놓습니다. */
            static void placeWidget( Widget& widget, const float2& offsetMin, const float2& offsetMax, bool bAutoSize )
            {
                WidgetLayoutSlot slot = widget.getLayoutSlot();
                slot._anchorMin       = float2{ 0.5f, 0.5f };
                slot._anchorMax       = float2{ 0.5f, 0.5f };
                slot._offsetMin       = offsetMin;
                slot._offsetMax       = offsetMax;
                slot._bAutoSize       = bAutoSize;
                slot._growHorizontal  = UIGrowDirection::Both;
                slot._growVertical    = UIGrowDirection::Both;
                widget.setLayoutSlot( slot );
                widget.setVisibility( WidgetVisibility::HitTestInvisible );
            }
        };
    } // namespace

    optional<AreaMapProjection> AreaMapProjection::make( const vector<AreaMapRoom>& listRoom, const float2& panelSize )
    {
        if ( listRoom.empty() )
            return nullopt;
        float2 boundsMin = listRoom.front()._min;
        float2 boundsMax = listRoom.front()._max;
        for ( const AreaMapRoom& room : listRoom )
        {
            boundsMin = float2{ MathUtil::min( boundsMin._x, room._min._x ), MathUtil::min( boundsMin._y, room._min._y ) };
            boundsMax = float2{ MathUtil::max( boundsMax._x, room._max._x ), MathUtil::max( boundsMax._y, room._max._y ) };
        }
        const float2 extent{ boundsMax._x - boundsMin._x, boundsMax._y - boundsMin._y };
        if ( extent._x <= 0.0f || extent._y <= 0.0f )
            return nullopt;
        optional<AreaMapProjection> projection{ std::in_place };
        projection->_center = float2{ ( boundsMin._x + boundsMax._x ) * 0.5f, ( boundsMin._y + boundsMax._y ) * 0.5f };
        projection->_scale  = MathUtil::min( panelSize._x / extent._x, panelSize._y / extent._y );
        return projection;
    }

    AreaMapScreen::AreaMapScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
    {
    }

    AreaMapScreen::~AreaMapScreen() = default;

    UIScreenHandle AreaMapDesc::open( UISubsystem& ui, string_view documentPath ) const
    {
        return ui.openScreen<AreaMapScreen>( documentPath, [this]( AreaMapScreen& screen )
        {
            PanelWidget* const pMap = screen.getTree().findWidget<PanelWidget>( hashed_string( AreaMapScreen::kMapName ) );
            if ( pMap == nullptr )
            {
                SW_LOG_ERROR_ID( "AreaMap.DocumentNeedsMap", "지도 문서 %# 에 '%#' 패널이 없습니다", screen.getDocumentPath().c_str(), AreaMapScreen::kMapName );
                return false;
            }
            return populateMap( *pMap );
        } );
    }

    AreaMapRoom AreaMapRoom::make( const AreaGraph& graph, const AreaDef& area, const hashed_string& currentAreaID )
    {
        AreaMapRoom room;
        room._min = float2{ area._x, area._y };
        room._max = float2{ area._x + area._width, area._y + area._height };
        if ( area._id == currentAreaID )
            room._state = AreaMapRoomState::Current;
        else if ( graph.isVisited( area._id ) )
            room._state = AreaMapRoomState::Visited;
        return room;
    }

    vector<AreaMapRoom> AreaMapRoom::collect( const AreaGraph& graph, const hashed_string& currentAreaID )
    {
        vector<AreaMapRoom> listRoom;
        for ( const AreaDef& area : graph.getAreas() )
        {
            if ( graph.isDiscovered( area._id ) )
                listRoom.push_back( make( graph, area, currentAreaID ) );
        }
        return listRoom;
    }

    bool AreaMapDesc::populateMap( PanelWidget& map ) const
    {
        using Internal = AreaMapScreenInternal;
        // 화면을 올리기 전이라 배치된 크기가 아직 없다 — 문서가 고정한 크기로 배율을 정한다.
        const WidgetLayoutSlot& mapSlot = map.getLayoutSlot();
        if ( mapSlot.hasFixedSize() == false )
        {
            SW_LOG_ERROR_ID( "AreaMap.NeedsFixedSize", "지도 패널 '%#' 은 슬롯에 _widthOverride · _heightOverride 를 적어야 합니다", map.getName().c_str() );
            return false;
        }
        map.clearChildren();
        map.setFlowDirection( TextDirection::LeftToRight ); // 오른쪽에서 왼쪽으로 쓰는 언어에서도 지도는 뒤집지 않는다
        const optional<AreaMapProjection> projection = AreaMapProjection::make( _listRoom, float2{ mapSlot._widthOverride, mapSlot._heightOverride } );
        if ( projection.has_value() == false )
            return true;
        for ( const AreaMapRoom& room : _listRoom )
        {
            // 화면은 아래가 +y 라 방의 위 변이 사각형의 시작이다.
            const float2            topLeft     = projection->computePanelPosition( float2{ room._min._x, room._max._y } );
            const float2            bottomRight = projection->computePanelPosition( float2{ room._max._x, room._min._y } );
            unique_ptr<BorderPanel> cell        = make_unique<BorderPanel>();
            cell->setStyleClass( Internal::getRoomClass( room._state ) );
            Internal::placeWidget( *cell, topLeft, bottomRight, false );
            (void)map.addChild( std::move( cell ) );
        }
        for ( const Marker& marker : _listMarker )
        {
            const float2           position = projection->computePanelPosition( marker._position );
            unique_ptr<TextWidget> label    = make_unique<TextWidget>();
            label->setStyleClass( Internal::kMarkerClass );
            label->setText( marker._label );
            Internal::placeWidget( *label, position, position, true );
            (void)map.addChild( std::move( label ) );
        }
        return true;
    }
} // namespace sw
