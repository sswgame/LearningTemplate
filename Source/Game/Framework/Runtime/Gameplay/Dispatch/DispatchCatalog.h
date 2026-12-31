/**
 * @file DispatchCatalog.h
 * @brief 출동 서비스(구급 · 경찰 …)와 심각도마다 보내는 인원 · 봉쇄 차 · 무전 대사입니다(`*.dispatch.xml`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    /** @brief 무전이 나가는 순간입니다. 대사의 사건 이름은 `서비스.순간` 입니다(`<Line event="Medic.arrived" …/>`). */
    ENUM()
    enum class DispatchRadioEvent : uint8
    {
        Called   ENUMERATOR( Text = "called" ) = 0, ///< 신고를 받았다
        Assigned ENUMERATOR( Text = "assigned" ),   ///< 거점에서 떠났다
        Arrived  ENUMERATOR( Text = "arrived" ),    ///< 첫 사람이 닿았다
        Blocked  ENUMERATOR( Text = "blocked" ),    ///< 도로를 막았다
        Cleared  ENUMERATOR( Text = "cleared" ),    ///< 일을 마쳤다(수배가 풀렸다)
        Count,
    };

    /** @brief 출동 서비스 하나입니다(`<Service id="Medic" callDelay="2" stay="8" arriveDistance="3"/>`). */
    REFLECT()
    struct SW_GAME_API DispatchServiceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0, Units = s )
        Duration _callDelay{ Duration::fromSeconds( 3 ) }; ///< 신고부터 거점을 떠날 때까지
        PROPERTY( Min = 0.0, Units = s )
        Duration _stay{ Duration::fromSeconds( 15 ) }; ///< 닿은 뒤 머무는 시간. 수배는 풀릴 때까지 머문다
        PROPERTY( Min = 0.5 )
        float32 _arriveDistance{ 4.0f }; ///< 이 안에 들면 닿은 것이다(m)
        PROPERTY( Min = 0.0, Units = s )
        Duration _refillDelay{ Duration::fromSeconds( 10 ) }; ///< 수배 동안 잃은 사람 · 봉쇄 차의 자리를 다시 채우기까지. 쓰러뜨리는 족족 나오지 않게 한다
    };

    /** @brief 서비스가 보내는 한 줄입니다(`<Unit service="Police" prefab="guid:…" count="2" minSeverity="2" block="true"/>`). */
    REFLECT()
    struct SW_GAME_API DispatchUnitDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _service{};
        PROPERTY( Required, Tooltip = "People need a NavMesh Agent, road blocks a Traffic Vehicle" )
        AssetRef<PrefabAsset> _prefab{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY( Min = 1, Tooltip = "Sent when the incident is at least this severe" )
        int32 _minSeverity{ 1 };
        PROPERTY()
        bool _bBlock{ false }; ///< 거점에서 오지 않고 사건 둘레의 차로를 막는 차다
    };

    /** @brief `<DispatchCatalog>` 루트의 칸입니다. */
    REFLECT()
    struct SW_GAME_API DispatchCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Service that answers a wanted level (empty: the law calls nobody)" )
        hashed_string _lawService{};
        PROPERTY( Min = 1.0 )
        float32 _blockRadius{ 60.0f }; ///< 사건에서 이 안을 지나는 차로를 막는다(m)
        PROPERTY( Min = 0.0 )
        float32 _blockAhead{ 30.0f }; ///< 사건에 가장 가까운 곳에서 차로를 따라 이만큼 앞을 막는다(m)
        PROPERTY( Min = 1.0 )
        float32 _blockSpacing{ 8.0f }; ///< 다른 차와 이만큼 떨어져야 봉쇄 차를 세운다(m)
        PROPERTY( Min = 0.1 )
        float32 _removeDistance{ 160.0f }; ///< 일을 마친 사람 · 차는 보이지 않을 때 치운다. 이보다 멀면 보여도 치운다(m)
        PROPERTY( Min = 0.05, Units = s )
        Duration _interval{ Duration::fromSeconds( 0.5 ) }; ///< 봉쇄 자리를 찾고(한 번에 사건마다 한 대) 떠난 것을 치우는 주기
        PROPERTY()
        Radians _viewHalfAngle{ Radians::fromDegrees( 60.0f ) }; ///< 플레이어 시선에서 이 안이면 보인다고 친다(화면보다 넓게)
        PROPERTY( Min = 0.0 )
        float32 _eyeHeight{ 1.6f }; ///< 시야선을 긋는 높이(m)
    };

    /**
     * @class DispatchCatalog
     * @brief 출동 데이터 한 벌입니다. 형식은 다음과 같습니다.
     * @code
     *     <DispatchCatalog lawService="Police" blockRadius="60" blockAhead="30">
     *       <Service id="Police" callDelay="3" arriveDistance="4"/>
     *       <Unit service="Police" prefab="guid:…" count="2"/>
     *       <Unit service="Police" prefab="guid:…" count="2" minSeverity="2" block="true"/>
     *       <Line event="Police.called" speaker="Radio" lineID="radio_police_called" length="1.5"/>
     *     </DispatchCatalog>
     * @endcode
     */
    class SW_GAME_API DispatchCatalog : public GameCatalog<DispatchServiceDef, XMLCatalog<DispatchCatalog>>
    {
        friend class XMLCatalog<DispatchCatalog>;

    public:
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".dispatch.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `DispatchCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "DispatchCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        const DispatchCatalogRootParams& getParams() const { return _params; }
        const vector<BarkLineDef>&       getLines() const { return _listLine; }
        /** @brief 서비스 @p serviceID 의 순간 @p radioEvent 가 내는 대사 사건 이름입니다. */
        static hashed_string makeRadioEvent( const hashed_string& serviceID, DispatchRadioEvent radioEvent );
        /**
         * @brief 심각도 @p severity 의 사건에 보낼 것을 한 명 · 한 대에 하나씩 늘어놓습니다. 낮은 심각도의 줄이 먼저라, 심각도가 올라도 앞서 보낸 차례는 그대로입니다.
         * @param crew 0 보다 크면 사람 수를 이 값으로 맞춥니다(수배 단계의 보안관 수 — 같은 수를 이 표에 다시 적지 않는다). 봉쇄 차에는 쓰지 않습니다.
         */
        vector<const DispatchUnitDef*> collectUnits( const hashed_string& serviceID, int32 severity, int32 crew, bool bBlock ) const;
        /** @brief 보낼 사람 · 차의 프리팹 경로를 더합니다 — 미리 읽기가 표와 함께 읽는다(`AssetLoadOperation::collectReferencedAssetPaths`). */
        void collectReferencedAssetPaths( vector<string>& inoutListPath ) const;

    private:
        static constexpr const utf8* kXMLRootName = "DispatchCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadService( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadUnit( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadLine( const XMLNode& node, ValidationContext& context );
        /** @brief 심각도 1 에 보낼 사람이 없는 서비스, 모르는 법 서비스, 아무도 내지 않는 사건의 대사에 오류를 적고 false 입니다. */
        [[nodiscard]] bool validate( ValidationContext& context ) const;
        bool               isRadioEvent( const hashed_string& eventName ) const;

    private:
        DispatchCatalogRootParams _params{};
        vector<DispatchUnitDef>   _listUnit{};
        vector<BarkLineDef>       _listLine{};
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, DispatchCatalog );
} // namespace sw
