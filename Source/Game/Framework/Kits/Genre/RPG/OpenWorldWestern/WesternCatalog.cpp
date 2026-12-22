#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct WesternCatalogInternal
        {
            /** @brief `_level` 이 낮은 쪽이 앞인지 반환합니다(추격 · 유대 · 데드아이 단계표 정렬용). */
            template <typename TDef>
            [[nodiscard]] static bool isLowerLevel( const TDef& lhs, const TDef& rhs )
            {
                return lhs._level < rhs._level;
            }

            /** @brief `_level` 순으로 정렬된 표에서 @p level 이하인 가장 높은 단계입니다. 없으면 nullptr 입니다. */
            template <typename TDef>
            [[nodiscard]] static const TDef* findHighestAtOrBelow( const vector<TDef>& listDef, int32 level )
            {
                const TDef* pFound = nullptr;
                for ( const TDef& def : listDef )
                {
                    if ( def._level <= level )
                        pFound = &def;
                }
                return pFound;
            }

            /** @brief `<PeltGrade scales="0,0.3,0.6,1">` — 0..3 성 네 값이 모두 있고 음수가 아니어야 합니다(음수면 가죽 값이 음수다). 아니면 오류이고 표를 바꾸지 않습니다. */
            [[nodiscard]] static bool readGradeScales( const XMLNode& node, ValidationContext& context, vector<float32>& outListScale )
            {
                float4 scales{};
                if ( XMLReadUtil::parseFloat4( node.getAttributeText( "scales" ), scales ) == false )
                {
                    context.addError( "WesternCatalog.PeltGradeScalesNeedsExactly", "<PeltGrade scales> needs exactly four numbers (0..3 stars)" );
                    return false;
                }
                const bool bAnyNegative = scales._x < 0.0f || scales._y < 0.0f || scales._z < 0.0f || scales._w < 0.0f;
                if ( bAnyNegative )
                {
                    context.addError( "WesternCatalog.PeltGradeScalesNegative", "<PeltGrade scales> must not be negative" );
                    return false;
                }
                outListScale.assign( { scales._x, scales._y, scales._z, scales._w } );
                return true;
            }
        };
    } // namespace

    WesternCatalog::WesternCatalog()
        : _crimeCatalog{}
        , _regionCatalog{}
        , _horseCatalog{}
        , _animalCatalog{}
        , _hitZoneCatalog{}
        , _honorActionCatalog{}
        , _listHonorTier{}
        , _listPursuit{}
        , _listBondLevel{}
        , _listDeadEyeLevel{}
        , _listGradeScale{}
        , _honorReputation{}
        , _bondExperience{}
        , _bondCurve{}
        , _survival{}
        , _currency{} // 루트 `currency` 가 필수다(WesternCatalogRootDef)
        , _extraHitPenalty{ 1 }
    {
        _listGradeScale = { 0.0f, 0.3f, 0.6f, 1.0f };
    }

    const WesternHonorTierDef* WesternCatalog::findHonorTier( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&WesternHonorTierDef::_name>( _listHonorTier, name );
    }

    const WesternPursuitDef* WesternCatalog::findPursuit( int32 wantedLevel ) const
    {
        return wantedLevel > 0 ? WesternCatalogInternal::findHighestAtOrBelow( _listPursuit, wantedLevel ) : nullptr;
    }

    const WesternDeadEyeLevelDef* WesternCatalog::findDeadEyeLevel( int32 level ) const
    {
        return WesternCatalogInternal::findHighestAtOrBelow( _listDeadEyeLevel, level );
    }

    int32 WesternCatalog::findDeadEyeLevelForHuntCount( int32 huntCount ) const
    {
        int32 level = 0;
        for ( const WesternDeadEyeLevelDef& def : _listDeadEyeLevel )
        {
            if ( def._huntCount <= huntCount )
                level = def._level; // 단계 순서로 정렬돼 있고 사냥 수는 단계가 오를수록 같거나 크다(`loadRoot` 가 검사한다)
        }
        return level;
    }

    const WesternBondLevelDef* WesternCatalog::findBondLevel( int32 level ) const
    {
        return WesternCatalogInternal::findHighestAtOrBelow( _listBondLevel, level );
    }

    float32 WesternSurvivalDef::clampCore( float32 value )
    {
        return MathUtil::clamp( value, 0.0f, WesternSurvival::kCoreMax );
    }

    float32 WesternSurvivalDef::computeRegenScale( float32 core ) const
    {
        return MathUtil::lerp( _minRegenScale, 1.0f, MathUtil::saturate( core / WesternSurvival::kCoreMax ) );
    }

    float32 WesternCatalog::getGradeScale( int32 stars ) const
    {
        if ( stars <= 0 || _listGradeScale.empty() )
            return 0.0f;
        const size_t index = MathUtil::min( static_cast<size_t>( stars ), _listGradeScale.size() - 1 );
        return _listGradeScale[index];
    }

    bool WesternCatalog::loadPeltGrade( const XMLNode& node, ValidationContext& context )
    {
        return WesternCatalogInternal::readGradeScales( node, context, _listGradeScale );
    }

    bool WesternHuntWeaponFragment::load( const XMLNode& node, ValidationContext& context )
    {
        auto [fragment, bFragmentRead] = XMLFields::readProperties<WesternHuntWeaponFragment>( node, context );
        *this                          = std::move( fragment );
        const bool bSizesWritten       = node.findAttribute( XMLFields::getFieldAttributeName( *this, _listSize ).c_str() ) != nullptr;
        const bool bSizesEmpty         = bSizesWritten && _listSize.empty(); // 구분자만 적으면 맞는 크기가 하나도 없는 무기가 된다
        if ( bFragmentRead && bSizesEmpty )
        {
            context.addError( "WesternCatalog.HuntWeaponSizesEmpty", "<HuntWeapon sizes> is empty (Small, Medium, Large)" );
            return false;
        }
        if ( _listSize.empty() == false )
        {
            _sizeMask = 0;
            for ( const WesternAnimalSize size : _listSize )
            {
                _sizeMask = static_cast<uint8>( _sizeMask | EnumUtil::bit<uint32>( size ) );
            }
        }
        return bFragmentRead;
    }

    XMLElementReadResult WesternCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<WesternCatalogRootDef>( context );
        if ( bRootDefRead )
        {
            _currency        = rootDef._currency;
            _extraHitPenalty = rootDef._extraHitPenalty;
        }
        using Element                          = XMLCatalogElement<WesternCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&WesternCatalog::_listPursuit>( "Pursuit" ),
            Element::of<&WesternCatalog::loadHonor>( "Honor" ),
            Element::of<&WesternCatalog::_listBondLevel>( "Bond" ),
            Element::of<&WesternCatalog::_bondExperience>( "BondExperience" ),
            Element::of<&WesternCatalog::_survival>( "Survival" ),
            Element::of<&WesternCatalog::_listDeadEyeLevel>( "DeadEye" ),
            Element::of<&WesternCatalog::loadPeltGrade>( "PeltGrade" ),
            Element::of<&WesternCatalog::_crimeCatalog>( "Crime" ),
            Element::of<&WesternCatalog::_regionCatalog>( "Region" ),
            Element::of<&WesternCatalog::_horseCatalog>( "Horse" ),
            Element::of<&WesternCatalog::_animalCatalog>( "Animal" ),
            Element::of<&WesternCatalog::_hitZoneCatalog>( "HitZone" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        VectorUtil::sort<SortStability::Stable>( _listPursuit, WesternCatalogInternal::isLowerLevel<WesternPursuitDef> );
        VectorUtil::sort<SortStability::Stable>( _listBondLevel, WesternCatalogInternal::isLowerLevel<WesternBondLevelDef> );
        VectorUtil::sort<SortStability::Stable>( _listDeadEyeLevel, WesternCatalogInternal::isLowerLevel<WesternDeadEyeLevelDef> );
        for ( size_t deadEyeIndex = 1; deadEyeIndex < _listDeadEyeLevel.size(); ++deadEyeIndex )
        {
            if ( _listDeadEyeLevel[deadEyeIndex]._huntCount < _listDeadEyeLevel[deadEyeIndex - 1]._huntCount )
                context.addError( "WesternCatalog.DeadEyeHuntsFalling", "<DeadEye level=\"%#\"> hunts must not be below the previous level's", _listDeadEyeLevel[deadEyeIndex]._level );
        }
        // 유대 단계는 기반 레벨 진행으로 센다. 단계 사이의 임계값 차이가 경험치 테이블이 된다(첫 단계가 시작점이다).
        vector<int64> listXPToNext;
        for ( size_t bondIndex = 1; bondIndex < _listBondLevel.size(); ++bondIndex )
        {
            const float32 gap = _listBondLevel[bondIndex]._experience - _listBondLevel[bondIndex - 1]._experience;
            if ( gap <= 0.0f )
                context.addError( "WesternCatalog.BondExperienceNotRising", "<Bond level=\"%#\"> xp must be above the previous level", _listBondLevel[bondIndex]._level );
            listXPToNext.push_back( MathUtil::max( int64{ 1 }, MathUtil::roundToInt<int64>( gap ) ) ); // 0.5 아래 차이가 반올림으로 0 이 되지 않게
        }
        _bondCurve.setTable( listXPToNext );
        return result;
    }

    bool WesternCatalog::loadHonor( const XMLNode& node, ValidationContext& context )
    {
        auto [range, bRangeRead] = XMLFields::readProperties<WesternHonorRangeDef>( node, context );
        if ( bRangeRead == false )
            return false; // 깨진 범위로 세력을 만들면 값을 뒤집힌 범위로 자른다
        bool       bValid = true;
        FactionDef faction;
        faction._id         = hashed_string( kHonorFactionID );
        faction._name       = "Honor";
        faction._minValue   = range._min;
        faction._maxValue   = range._max;
        faction._startValue = range._start;
        _listHonorTier.clear();
        for ( const XMLNode child : node.children( "Tier" ) )
        {
            // 한 원소가 두 스키마(경계와 효과)로 읽힌다 — 서로의 칸은 손으로 읽는 칸으로 넘긴다.
            auto [bound, bBound]   = XMLFields::readProperties<WesternHonorTierBoundDef>( child, context, &XMLFields::isFieldName<WesternHonorTierDef> );
            auto [effect, bEffect] = XMLFields::readProperties<WesternHonorTierDef>( child, context, &XMLFields::isFieldName<WesternHonorTierBoundDef> );
            if ( bBound == false || bEffect == false )
            {
                bValid = false;
                continue;
            }
            ReputationTier tier;
            tier._name     = effect._name;
            tier._minValue = bound._min;
            faction._listTier.push_back( tier );
            _listHonorTier.push_back( effect );
        }
        VectorUtil::sort<SortStability::Stable>( faction._listTier, []( const ReputationTier& lhs, const ReputationTier& rhs )
        { return lhs._minValue < rhs._minValue; } );
        for ( const XMLNode child : node.children( "Action" ) )
        {
            auto [action, bActionRead] = XMLFields::readProperties<WesternHonorActionDef>( child, context );
            if ( bActionRead )
                bValid = GameDataXML::addUnique( action, context, _honorActionCatalog ) && bValid;
            else
                bValid = false;
        }
        return GameDataXML::addUnique( faction, context, _honorReputation ) && bValid;
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( WesternFood, WesternFoodFragment );
    SW_ITEM_FRAGMENT( WesternClothing, WesternClothingFragment );
    SW_ITEM_FRAGMENT( WesternHuntWeapon, WesternHuntWeaponFragment );

    /** @brief `WesternCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Western, WesternCatalog, SW_KIT_API, WesternCatalog::kAssetType.withLoader( AssetTypeLoader::of<WesternCatalog>( MemoryTag::Game ) ) );
} // namespace sw
