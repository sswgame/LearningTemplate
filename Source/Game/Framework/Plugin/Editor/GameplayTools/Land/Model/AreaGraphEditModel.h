/**
 * @file AreaGraphEditModel.h
 * @brief 지역 그래프(`*.areas.xml`)의 편집 모델 — 방 사각형의 자리 · 크기 · 지역과 방 사이 연결(종류 · 조건 · 일방통행). ImGui 를 모릅니다.
 * @details 방 사각형의 값은 런타임(`AreaGraph`)이 읽은 것이고, 연결의 글(종류 · 조건)은 원문의 속성이다(런타임은 조건을 컴파일한 꼴로만 든다).
 *          조건 문법 · 선언하지 않은 플래그 · 모르는 방의 판정은 로더의 것이고 기반(`CatalogDomainEditModel`)이 새 경고 · 오류를 낳는 편집을 넣지 않는다.
 *          방 id 를 바꾸는 명령은 없다: 디렉터 · 월드 지도 · 던전 카탈로그가 id 로 방을 가리켜 이 파일만 고치면 다른 파일이 끊긴다.
 *          방 지도를 평면에서 놓고 문으로 잇는 창은 메트로배니아 · 던전 게임의 방 편집기(언리얼 World Partition 미니맵, LDtk 의 월드 보기)가 맡는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Panels/Catalog/Model/CatalogDomainEditModel.h"

#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw::editor
{
    /** @brief 방 하나입니다. */
    struct AreaRow
    {
        string _id{};
        string _name{};   ///< 원문의 `name`. 적지 않았으면 빈 글이다(런타임은 id 를 쓴다)
        string _region{}; ///< 원문의 `region`
        float2 _min{};    ///< 왼쪽 아래 모서리
        float2 _max{};    ///< 오른쪽 위 모서리
        int32  _element{ 0 };

        float2 getCenter() const { return float2{ ( _min._x + _max._x ) * 0.5f, ( _min._y + _max._y ) * 0.5f }; }
    };

    /** @brief 방 사이 연결 하나입니다. */
    struct AreaLinkRow
    {
        string _kind{};
        string _requires{}; ///< 원문의 조건 글. 비면 늘 열려 있다
        uint32 _from{ 0 };  ///< `getAreaRows()` 의 번호
        uint32 _to{ 0 };
        int32  _element{ 0 };
        bool   _bOneWay{ false };
    };

    /**
     * @class AreaGraphEditModel
     * @brief 파일 머리말 참고.
     */
    class AreaGraphEditModel final : public CatalogDomainEditModel
    {
    public:
        /** @brief 방의 네 변이 놓이는 걸음(m)입니다. 방 사각형 걷기(`AreaGraph::walk`)는 변을 맞댄 방만 넘어가므로 이웃한 변이 같은 값에 서야 한다. */
        static constexpr float32 kSnapStep = 1.0f;

        explicit AreaGraphEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction = {} );

        const vector<AreaRow>&     getAreaRows() const { return _listArea; }
        const vector<AreaLinkRow>& getLinkRows() const { return _listLink; }
        /** @brief 연결 @p link 의 두 방이 변을 맞댔거나 겹치면 true 입니다. 아니면 사각형 걷기로는 지날 수 없는 연결이다(환풍구 · 순간 이동은 게임이 옮긴다). */
        [[nodiscard]] bool isTouching( const AreaLinkRow& link ) const;

        /** @brief 방의 왼쪽 아래 모서리를 @p corner 로 옮깁니다(크기는 그대로, 걸음에 맞춘다). 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool moveArea( uint32 area, const float2& corner );
        /** @brief 방의 오른쪽 위 모서리를 @p corner 로 옮깁니다(맞은편 모서리는 그대로, 한 걸음보다 작아지지 않는다). 바뀐 것이 없으면 false 입니다. */
        [[nodiscard]] bool resizeArea( uint32 area, const float2& corner );
        /** @brief 방의 보이는 이름을 적습니다. 빈 글이면 칸을 뺀다(런타임은 id 를 쓴다). */
        [[nodiscard]] bool setAreaName( uint32 area, string_view name );
        /** @brief 방의 지역을 적습니다. 빈 글이면 칸을 뺀다. */
        [[nodiscard]] bool setAreaRegion( uint32 area, string_view region );
        /** @brief 지도의 오른쪽 끝에 새 방을 더하고 그 번호를 돌려줍니다. @p neighbor 가 있는 방이면 그 방의 지역 · 아랫변을 따른다. 넣지 못했으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> addArea( uint32 neighbor );
        /** @brief 방과 그 방에 닿은 연결을 한 단계로 뺍니다(모르는 방을 잇는 연결이 남은 파일은 로더가 읽지 않는다). 마지막 방은 빈 그래프가 되어 로더가 거절한다. */
        [[nodiscard]] bool removeArea( uint32 area );

        /** @brief 두 방을 양방향으로 잇습니다. 같은 방이거나 이미 이어진 두 방이면 false 입니다. */
        [[nodiscard]] bool addLink( uint32 from, uint32 to );
        [[nodiscard]] bool removeLink( uint32 link );
        /** @brief 연결의 종류 이름(문 · 통로 — 게임이 정한다)을 적습니다. 빈 글이면 칸을 뺀다. */
        [[nodiscard]] bool setLinkKind( uint32 link, string_view kind );
        /** @brief 연결의 조건(플래그 조건식)을 적습니다. 빈 글이면 늘 열린 연결이다. 틀린 식 · 선언하지 않은 플래그는 로더가 거절한다. */
        [[nodiscard]] bool setLinkCondition( uint32 link, string_view condition );
        [[nodiscard]] bool setLinkOneWay( uint32 link, bool bOneWay );

    private:
        bool loadRuntime( string_view text ) override;
        void rebuildRows() override;
        /** @brief 원소의 글 속성을 적습니다. 빈 글이면 속성을 빼고, 지금 값과 같으면 false 입니다. */
        [[nodiscard]] bool setText( int32 element, string_view name, string_view value );
        /** @brief 지금 방 가운데 id 가 @p id 인 것의 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findArea( string_view id ) const;

    private:
        AreaGraph           _graph;    ///< 지금 원문을 런타임 로더로 읽은 사본
        vector<AreaRow>     _listArea; ///< 방(문서 순서)
        vector<AreaLinkRow> _listLink; ///< 연결(문서 순서)
    };
} // namespace sw::editor
