/**
 * @file AreaMapScreen.h
 * @brief 드러난 방을 한 화면에 맞춰 그리는 전체 지도 화면입니다(메트로배니아 · 던전 지도).
 * @details 여는 순간의 지도를 그린다. 지도를 연 동안 방을 옮기는 게임은 닫고 다시 연다. 방의 색과 테두리는 스타일 시트의 클래스(`area`, `visited`, `current`)가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AreaGraph;
    class PanelWidget;
    class UISubsystem;
    struct AreaDef;

    /** @brief 지도에 그린 방의 상태입니다. */
    ENUM()
    enum class AreaMapRoomState : uint8
    {
        Discovered, ///< 있는 줄만 안다
        Visited,    ///< 들어가 봤다
        Current,    ///< 지금 있다
    };

    /** @brief 지도의 방 사각형입니다. 좌표는 `AreaDef` 와 같다(위가 +y). */
    struct SW_KIT_CLIENT_API AreaMapRoom
    {
        float2           _min{};
        float2           _max{};
        AreaMapRoomState _state{ AreaMapRoomState::Discovered };

        /** @brief 방 @p area 를 @p graph 의 방문 상태로 옮깁니다. 보일 방을 스스로 고르는 게임(지도 아이템)이 방마다 부릅니다. */
        static AreaMapRoom make( const AreaGraph& graph, const AreaDef& area, const hashed_string& currentAreaID );
        /** @brief @p graph 에서 발견한 방을 모두 옮깁니다. */
        static vector<AreaMapRoom> collect( const AreaGraph& graph, const hashed_string& currentAreaID );
    };

    /** @brief 지도 위의 글 표시입니다(상점 · 저장 자리 · 목표). 글은 부른 쪽이 현지화해 넘긴다. */
    struct AreaMapMarker
    {
        float2 _position{};
        string _label{};
    };

    /** @brief 지도 한 장입니다. */
    REFLECT( DevReflect )
    struct SW_KIT_CLIENT_API AreaMapDesc
    {
        REFLECT_BODY( DevReflect );
        vector<AreaMapRoom>   _listRoom{};
        vector<AreaMapMarker> _listMarker{};

        /** @brief 문서 @p documentPath 로 이 지도의 화면(`AreaMapScreen`)을 엽니다. 열지 못하면 무효 핸들입니다. */
        UIScreenHandle open( UISubsystem& ui, string_view documentPath ) const;

    private:
        /** @brief 패널 @p map 의 자식을 이 지도로 다시 짓습니다. 발견한 방이 없으면 비웁니다. 패널 크기가 고정되지 않았으면 오류를 남기고 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool populateMap( PanelWidget& map ) const;
    };

    /** @brief 지도 좌표를 패널 가운데 기준의 UI 단위(아래가 +y)로 옮깁니다. 가로세로 비율을 지킨다. */
    struct SW_KIT_CLIENT_API AreaMapProjection
    {
        float2  _center{};
        float32 _scale{ 1.0f };

        /** @brief @p listRoom 이 모두 @p panelSize 안에 들어오는 가장 큰 배율입니다. 방이 없거나 넓이가 없으면 빈 값입니다. */
        [[nodiscard]] static optional<AreaMapProjection> make( const vector<AreaMapRoom>& listRoom, const float2& panelSize );

        float2 computePanelPosition( const float2& mapPosition ) const { return float2{ ( mapPosition._x - _center._x ) * _scale, ( _center._y - mapPosition._y ) * _scale }; }
    };

    /**
     * @class AreaMapScreen
     * @brief 문서의 `Map` 패널에 방과 표시를 짓는 화면입니다(`AreaMapDesc::open` 이 연다). `Map` 의 슬롯은 크기를 고정해야 합니다(`_widthOverride` · `_heightOverride`). 문서의 `Close` 는 기반이 닫는다.
     */
    class SW_KIT_CLIENT_API AreaMapScreen : public UIScreen
    {
    public:
        static constexpr const utf8* kMapName = "Map";

        AreaMapScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~AreaMapScreen() override;
    };
} // namespace sw
