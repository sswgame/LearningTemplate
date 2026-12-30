/**
 * @file AreaGraph.h
 * @brief 방과 지역의 그래프를 정의합니다.
 * @details 방문과 발견(지도 공개), 조건으로 잠긴 문, 길 찾기, 탐색률(메트로배니아의 %), 지금 막힌 문(다음 목표 힌트)을 다룬다.
 *          메트로배니아의 지도, 젤다 던전의 열쇠 문, 루이지 맨션과 생존 공포 게임의 저택 방, 리썰 컴퍼니 시설의 구역이 같은 구조이다.
 *          잠금 조건은 `GameFlags` 조건식이라서 열쇠, 능력, 퀘스트 진행을 같은 방식으로 적는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AreaGraph;
    class GameFlags;
    class XMLNode;

    /** @brief 방 하나입니다. 위치(왼쪽 아래 모서리)와 크기는 지도 그리기와 방 사각형 걷기(`AreaGraph::walk`)가 쓰고, 길 찾기는 쓰지 않습니다. */
    REFLECT()
    struct SW_GAME_API AreaDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _name{}; ///< 적지 않으면 id (`addArea`)
        PROPERTY()
        hashed_string _region{}; ///< 지역(층, 구역). 지역별 완료율의 단위다
        PROPERTY()
        float32 _x{ 0.0f };
        PROPERTY()
        float32 _y{ 0.0f };
        PROPERTY( Name = "w", Min = 0.0 )
        float32 _width{ 1.0f };
        PROPERTY( Name = "h", Min = 0.0 )
        float32 _height{ 1.0f };

        /** @brief 방 사각형의 가운데입니다. */
        float2 getCenter() const { return float2{ _x + _width * 0.5f, _y + _height * 0.5f }; }
        /** @brief @p position 이 방 사각형 안이면 true 입니다(왼쪽 · 아래 변은 안, 오른쪽 · 위 변은 이웃 방의 것). */
        bool contains( const float2& position ) const { return _x <= position._x && position._x < _x + _width && _y <= position._y && position._y < _y + _height; }
        /** @brief @p position 을 변에서 @p margin 안쪽의 방 사각형으로 자릅니다. */
        float2 clamp( const float2& position, float32 margin ) const;
    };

    /** @brief 방 사이 연결 한 줄(`<Link from to type oneWay requires/>`)의 칸입니다. 조건(`requires`)은 조건 글이라 그래프가 푼다. */
    REFLECT()
    struct SW_GAME_API AreaLinkParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _from{};
        PROPERTY( Required )
        hashed_string _to{};
        PROPERTY()
        hashed_string _type{};
        PROPERTY()
        bool _bOneWay{ false }; ///< 적지 않으면 양방향이다
        PROPERTY()
        string _requires{};
    };

    /** @brief 방 사이의 연결입니다. 문, 통로, 일방통행 낭떠러지가 있습니다. */
    struct AreaLink
    {
        hashed_string _from{};
        hashed_string _to{};
        hashed_string _type{};                        ///< `Door`, `Passage`, `Vent` … 게임이 정한다
        ConditionExpr _requires{};                    ///< 읽을 때 컴파일한 플래그 조건식. 비면 늘 열려 있다
        int32         _fromIndex{ 0 };                ///< `_from` 의 방 번호. 두 방이 모두 표에 있는 연결만 남아 없음이 없다(`addLink`)
        int32         _toIndex{ 0 };                  ///< `_to` 의 방 번호
        uint8         _bOneWay{ SW_FALSE };           ///< `_from` → `_to` 로만 지난다
        uint8         _bInvalidCondition{ SW_FALSE }; ///< 조건식을 컴파일하지 못했다. 늘 잠기며 읽기 오류다
    };

    /**
     * @class AreaRoutes
     * @brief 한 방에서 지금 지날 수 있는 연결로 닿는 모든 방까지의 가장 짧은 길입니다(`AreaGraph::computeRoutes`).
     * @details 목표가 여럿이면 한 번 만들어 모두에 묻는다(목표마다 `tryGetPath` 를 부르면 그래프를 목표 수만큼 훑는다). 그래프를 빌리므로 지역 변수로만 쓴다.
     */
    class SW_GAME_API AreaRoutes
    {
        friend class AreaGraph;

    public:
        /** @brief @p toID 까지 지나는 연결 수입니다(출발한 방이면 0). 길이 없으면 값이 없습니다. */
        [[nodiscard]] optional<int32> findStepCount( const hashed_string& toID ) const;
        /** @brief @p toID 로 가는 길의 다음 방입니다. 길이 없거나 이미 그곳이면 빈 이름입니다. */
        hashed_string findNextArea( const hashed_string& toID ) const;

    private:
        explicit AreaRoutes( const AreaGraph& graph )
            : _pGraph{ &graph }
        {
        }

        /** @brief 닿는 방의 번호입니다. 모르는 방이거나 길이 없으면 값이 없습니다. */
        [[nodiscard]] optional<int32> findReachedIndex( const hashed_string& toID ) const;

    private:
        const AreaGraph* _pGraph;
        vector<int32>    _listStep{};   ///< 방마다 지나는 연결 수(닿지 못하면 `constant::InvalidIndex::kInt32`)
        vector<int32>    _listParent{}; ///< 방마다 길의 앞 방(출발한 방과 닿지 못한 방은 `constant::InvalidIndex::kInt32`)
    };

    /**
     * @class AreaGraph
     * @brief `<AreaGraph>` 를 읽고 탐색 상태를 보관합니다.
     * @code
     *     <AreaGraph><Area id="hall" name="Hall" x="0" y="0" w="10" h="8" region="Mansion1F"/>
     *         <Link from="hall" to="kitchen" requires="hasKey_red" oneWay="false" type="Door"/></AreaGraph>
     * @endcode
     *          연결 조건은 팩의 플래그 표(`*.flags.xml`)에 선언한 플래그만 읽는다(`GameFlags::makeNameResolver`). 선언하지 않은 이름은 읽기 오류다.
     * @details 방에 들어가면 방문과 발견이 되고, 그 방에서 나가는 연결의 반대편 방도 발견된다. 문이 잠겨 있어도 문 너머가 지도에 보인다.
     *          길 찾기는 너비 우선이라 지나는 문 수가 가장 적은 길을 찾는다. 같은 길이 여럿이면 연결을 읽은 순서로 정해지므로 늘 같은 답이 나온다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API AreaGraph : public XMLCatalog<AreaGraph>
    {
        friend class XMLCatalog<AreaGraph>;
        friend class AreaRoutes;

    public:
        // 원소 이름이다(`loadRoot` 가 읽고 편집 모델이 찾아 더한다).
        static constexpr const utf8* kAreaElement = "Area";
        static constexpr const utf8* kLinkElement = "Link";

        /** @brief 세이브에 싣는 방문 · 발견한 방 id(이름 순)입니다. 그래프 사본과 따로 읽고 끝까지 맞을 때만 `AreaGraph::restoreProgress` 로 되돌립니다. */
        struct Progress
        {
            vector<hashed_string> _listVisited{};
            vector<hashed_string> _listDiscovered{};

            /** @brief 방문 줄, 발견 줄 차례로 읽고 씁니다. 키트 세이브가 같은 차례를 한 곳에서 지키게 한다. */
            template <typename TStateIO>
            void serializeLists( TStateIO& io )
            {
                io.list( _listVisited );
                io.list( _listDiscovered );
            }
        };

        /** @brief 방 사각형 걷기 한 번의 결과입니다(`AreaGraph::walk`). 포인터는 다음 읽기까지 유효합니다. */
        struct WalkResult
        {
            float2          _position{ 0.0f, 0.0f };
            const AreaDef*  _pEntered{ nullptr }; ///< 이번에 넘어간 방(없으면 같은 방에 있다)
            const AreaLink* _pBlocked{ nullptr }; ///< 지날 수 없어 막은 연결(벽에 막혔거나 막히지 않았으면 nullptr)
        };

        REFLECT_BODY( DevReflect );
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<AreaGraph>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".areas.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `AreaGraph.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "AreaGraph", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        AreaGraph();

        /** @brief 방문과 발견을 모두 지웁니다(새 게임). */
        void resetState();
        /** @brief 방과 연결을 모두 지웁니다. 코드로 그래프를 만들 때 처음에 부릅니다. */
        void clear();
        /**
         * @brief 방을 더합니다. 절차 생성이나 다른 카탈로그 안에 적은 방에 씁니다. 같은 id 가 있으면 false 이며, 탐색 상태는 새 방만 비어 있게 늘립니다.
         */
        [[nodiscard]] bool addArea( const AreaDef& area );
        /**
         * @brief 두 방을 잇습니다. 모르는 방이거나 같은 방이면 더하지 않고 `Error::Type::NotFound` 입니다.
         * @details 조건식이 문법에 맞지 않거나 선언하지 않은 그냥 이름을 쓰면 늘 잠긴 채로 더하고 컴파일 오류(`Error::Type::InvalidArgument`, 대상에 까닭)를 돌려준다.
         * @param condition `GameFlags` 조건식이다. 팩의 플래그 표에 선언한 플래그만 읽는다. 비면 늘 열려 있다.
         */
        [[nodiscard]] expected<void> addLink( const hashed_string& from, const hashed_string& to, const hashed_string& type, string_view condition, bool bOneWay );
        /** @brief 방에 들어갑니다. 방문과 발견이 되고 이웃 방도 발견됩니다. 처음 방문이면 true 이고, 없는 방은 false 입니다. */
        bool enterArea( const hashed_string& areaID );
        /** @brief 지역의 방을 모두 드러냅니다(층 지도). 새로 드러난 수를 반환합니다. */
        int32 discoverRegion( const hashed_string& region );

        /** @brief @p fromID 에서 @p toID 로 바로 이어진 연결을 지금 지날 수 있으면 true 입니다. 방향과 잠금을 봅니다. */
        bool canTraverse( const hashed_string& fromID, const hashed_string& toID, const GameFlags& flags ) const;
        /** @brief @p position 을 담은 첫 방입니다. 없으면 nullptr 입니다. */
        const AreaDef* findAreaAt( const float2& position ) const;
        /**
         * @brief 방 @p areaID 의 @p from 에서 @p delta 만큼 걷습니다. 사각형 밖의 자리가 지날 수 있는 이웃 방이면 넘어가고, 아니면 이 방 안에 멈춥니다(막은 연결이 있으면 답에 담는다).
         * @details 방은 변을 맞댄 사각형으로 놓는다. 넘어간 뒤의 탐색 상태(`enterArea`)는 부르는 쪽이 정한다.
         */
        WalkResult walk( const hashed_string& areaID, const float2& from, const float2& delta, const GameFlags& flags ) const;
        /**
         * @brief 지금 지날 수 있는 연결만으로 가는 가장 짧은 길(지나는 연결 수)을 찾습니다.
         * @param outListArea 출발과 도착을 포함한 방 순서이다. 길이 없으면 비운다.
         */
        [[nodiscard]] bool tryGetPath( const hashed_string& fromID, const hashed_string& toID, const GameFlags& flags, vector<hashed_string>& outListArea ) const;
        /** @brief @p fromID 에서 지금 지날 수 있는 연결로 닿는 모든 방까지의 길을 한 번에 찾습니다. 모르는 방이면 어디에도 닿지 않습니다. */
        AreaRoutes computeRoutes( const hashed_string& fromID, const GameFlags& flags ) const;
        /** @brief 방문한 방을 모든 방으로 나눈 비율(0..1)입니다. */
        float32 computeExplorationRatio() const;

        /** @brief 세이브용으로 방문 · 발견한 방 id 를 이름 순으로 담아 반환합니다. */
        Progress captureProgress() const;
        /** @brief 세이브에서 복원합니다. 방문한 방은 발견도 됩니다. 모르는 id 는 건너뜁니다. */
        void restoreProgress( const Progress& progress );

        bool                    isVisited( const hashed_string& areaID ) const;
        bool                    isDiscovered( const hashed_string& areaID ) const;
        const AreaDef*          findArea( const hashed_string& areaID ) const { return _catalog.find( areaID ); }
        const vector<AreaDef>&  getAreas() const { return _catalog.getAll(); }
        const vector<AreaLink>& getLinks() const { return _listLink; }
        int32                   getVisitedCount() const { return _visitedCount; }

    private:
        /** @brief 두 방을 바로 잇는 첫 연결입니다(방향 · 잠금은 보지 않는다). 없으면 nullptr 입니다. */
        const AreaLink* findLinkBetween( const hashed_string& firstID, const hashed_string& secondID ) const;
        /** @brief 방을 지도에 드러냅니다. 지도 아이템과 힌트가 씁니다. 새로 드러났으면 true 입니다. */
        FUNCTION( TestCallable )
        bool discoverArea( const hashed_string& areaID );

    private:
        static constexpr const utf8* kXMLRootName = "AreaGraph"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadArea( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadLink( const XMLNode& node, ValidationContext& context );
        /** @brief 연결을 @p fromIndex 쪽에서 지나면 닿는 방을 반환합니다. 그 방향으로 지날 수 없으면 비어 있으며, 잠금은 보지 않습니다. */
        [[nodiscard]] optional<int32> findOtherSide( const AreaLink& link, int32 fromIndex ) const;
        bool                          isUnlocked( const AreaLink& link, const GameFlags& flags ) const;
        void                          markVisited( int32 areaIndex );
        void                          fillMarkedAreas( const vector<uint8>& listMark, vector<hashed_string>& outListArea ) const;

    private:
        GameCatalog<AreaDef>  _catalog;
        vector<AreaLink>      _listLink;
        vector<vector<int32>> _listAdjacency;  ///< 방마다 닿은 연결의 인덱스(읽은 순서)
        vector<uint8>         _listVisited;    ///< 방마다 SW_TRUE/SW_FALSE
        vector<uint8>         _listDiscovered; ///< 방마다
        int32                 _visitedCount;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<AreaGraph>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, AreaGraph );
} // namespace sw
