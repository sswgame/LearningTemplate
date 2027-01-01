#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"

#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief `<PartySeries>` 루트의 속성입니다. */
    REFLECT()
    struct PartyRoundSeriesRootParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _winScore{ 1 };
        PROPERTY( Name = "placementPoints" )
        vector<int32> _listPlacementPoint{}; ///< 비면 기본 설정의 순위 점수
    };

    namespace
    {
        /** @brief 파티 기본 설정입니다. 순위 점수는 3, 2, 1, 0 이고, 먼저 5점을 얻으면 우승합니다. 함께 닿아 총점까지 같으면 서든 데스이며, 라운드 시간과 대기는 시리즈가 세지 않습니다. */
        RoundSeriesRules makeDefaultSettings()
        {
            RoundSeriesRules settings;
            settings._listPlacementPoint = { 3, 2, 1, 0 };
            settings._winScore           = 5;
            settings._tieRule            = RoundSeriesTieRule::SuddenDeath;
            return settings;
        }
    } // namespace

    PartyRoundSeries::PartyRoundSeries()
        : _seriesSettings{ makeDefaultSettings() }
    {
    }

    XMLElementReadResult PartyRoundSeries::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 승리 점수와 순위 점수는 적지 않으면 기본 설정이다(XMLCatalog 가 새 시리즈에 읽어 옮긴다). 적었으면 모두 읽혀야 한다. 깨진 값은 오류를 남기고 이 파일을 읽지 않는다(깨진 값을 건너뛰어 순위가 밀리지 않게).
        // 루트 속성의 판정은 문맥에 적고 파일을 버리는 자리에서 낸다.
        PartyRoundSeriesRootParams params;
        params._winScore = _seriesSettings._winScore;
        if ( root.overlayProperties( params, context, &XMLFields::isChildReadByCaller ) == false )
            return XMLElementReadResult::makeFailed();
        for ( const int32 point : params._listPlacementPoint )
        {
            if ( point < 0 )
            {
                context.addError( "PartyRoundSeries.PlacementPointsNeedsIntegersMore", "<%#> placement points need integers of 0 or more (%#)", root.getName(), point );
                return XMLElementReadResult::makeFailed();
            }
        }
        // 틀린 판은 readProperties 가 알리고, 하나라도 있으면 파일째 읽지 않는다.
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows );
        if ( result.isLoaded() == false )
            return result;
        _seriesSettings._winScore = params._winScore;
        if ( params._listPlacementPoint.empty() == false )
            _seriesSettings._listPlacementPoint = std::move( params._listPlacementPoint );
        return result;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<PartyRoundSeries>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( PartyRoundSeries, PartyRoundSeries, SW_KIT_API, PartyRoundSeries::kAssetType.withLoader( AssetTypeLoader::of<PartyRoundSeries>( MemoryTag::Game ) ) );
} // namespace sw

#include "PartyRoundSeries.cpp.gen.inl"
