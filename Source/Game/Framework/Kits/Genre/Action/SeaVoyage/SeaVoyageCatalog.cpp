#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSimulation.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageSnapshot.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief `<SeaVoyageCatalog>` 루트의 속성입니다. */
    REFLECT()
    struct SeaVoyageCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 보물과 항구 강화 값의 통화
    };

    SeaVoyageCatalog::SeaVoyageCatalog()
        : _currency{}
    {
    }

    XMLElementReadResult SeaVoyageCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<SeaVoyageCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _currency                           = rootDef._currency;
        const XMLElementReadResult elements = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows ); // 틀린 항목이 하나라도 있으면 로드 실패다
        if ( elements.isClean() == false )
            return elements;
        return isWithinSnapshotLimits( context ) ? elements : XMLElementReadResult::makeFailed();
    }

    bool SeaVoyageCatalog::isWithinSnapshotLimits( ValidationContext& context ) const
    {
        int32 hiredCrew = 0;
        for ( const SeaUpgradeDef& upgrade : _upgrades.getAll() )
        {
            hiredCrew += upgrade._crew;
        }
        bool bFits = true;
        for ( const SeaShipDef& ship : _ships.getAll() )
        {
            if ( ship._crewCount + hiredCrew > static_cast<int32>( SeaShipSnapshot::kMaxCrew ) )
            {
                context.addError( "SeaVoyage.TooMuchCrew", "배 '%#' 의 선원 %#명에 강화로 고용하는 %#명을 더하면 상태에 싣는 %#명을 넘습니다", ship._id.c_str(), ship._crewCount, hiredCrew,
                                  SeaShipSnapshot::kMaxCrew );
                bFits = false;
            }
            // 두 배가 함께 쏘므로 한 척이 상태 칸의 절반을 넘지 않는다
            const float32 ballCount = SeaVoyageSimulation::computeMaxBallsInFlight( ship );
            if ( ballCount > static_cast<float32>( SeaVoyageSnapshot::kMaxBalls / 2 ) )
            {
                context.addError( "SeaVoyage.TooManyBalls", "배 '%#' 의 포탄이 동시에 %#발까지 떠 상태에 싣는 한 척 몫 %#발을 넘습니다(함포 수 · 사거리 ÷ 탄속 · 장전 시간)", ship._id.c_str(), ballCount,
                                  SeaVoyageSnapshot::kMaxBalls / 2 );
                bFits = false;
            }
        }
        return bFits;
    }

    /** @brief `SeaVoyageCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( SeaVoyage, SeaVoyageCatalog, SW_KIT_API, SeaVoyageCatalog::kAssetType.withLoader( AssetTypeLoader::of<SeaVoyageCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "SeaVoyageCatalog.cpp.gen.inl"
