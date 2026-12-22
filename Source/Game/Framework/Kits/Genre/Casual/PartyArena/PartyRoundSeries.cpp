#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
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
} // namespace sw

namespace sw
{
    PartyRoundSeries::PartyRoundSeries()
        : _listRound{}
        , _seriesSettings{ makeDefaultSettings() }
    {
    }

    XMLElementReadResult PartyRoundSeries::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 승리 점수와 순위 점수는 적지 않으면 기본 설정이다(XMLCatalog 가 새 시리즈에 읽어 옮긴다). 적었으면 모두 읽혀야 한다. 깨진 값은 오류를 남기고 이 파일을 읽지 않는다(깨진 값을 건너뛰어 순위가 밀리지 않게).
        // 루트 속성의 판정은 문맥에 적고 파일을 버리는 자리에서 낸다.
        int32 winScore = _seriesSettings._winScore;
        if ( root.readAttributeInRange( "winScore", Requirement::Optional, 1, MathUtil::kMaxInt32, winScore, context ) == false )
            return XMLElementReadResult::makeFailed();
        const string_view points = root.getAttributeText( "placementPoints" );
        vector<int32>     listPlacementPoint;
        if ( points.empty() == false )
        {
            bool bPoints = true;
            StringUtil::forEachToken( points, XMLReadUtil::kListSeparators, [&]( string_view token )
            {
                int32      value  = 0;
                const bool bValue = StringUtil::parseInt( token, value ) && value >= 0;
                if ( bValue )
                    listPlacementPoint.push_back( value );
                else
                    bPoints = false;
            } );
            if ( bPoints == false )
            {
                context.addError( "PartyRoundSeries.PlacementPointsNeedsIntegersMore", "<%# placementPoints=\"%#\"> needs integers of 0 or more", root.getName(), points );
                return XMLElementReadResult::makeFailed();
            }
        }
        // 틀린 판은 readProperties 가 알리고, 하나라도 있으면 파일째 읽지 않는다.
        using Element                          = XMLCatalogElement<PartyRoundSeries>;
        static constexpr Element kArrElement[] = {
            Element::of<&PartyRoundSeries::_listRound>( "Round" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        if ( result.isLoaded() == false )
            return result;
        _seriesSettings._winScore = winScore;
        if ( points.empty() == false )
            _seriesSettings._listPlacementPoint = listPlacementPoint;
        return result;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<PartyRoundSeries>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( PartyRoundSeries, PartyRoundSeries, SW_KIT_API, PartyRoundSeries::kAssetType.withLoader( AssetTypeLoader::of<PartyRoundSeries>( MemoryTag::Game ) ) );
} // namespace sw
