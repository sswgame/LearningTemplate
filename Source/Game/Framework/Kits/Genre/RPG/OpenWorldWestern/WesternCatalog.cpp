#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternSurvival.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include <algorithm>

namespace sw
{
    /** @brief `<PeltGrade>` 의 칸입니다. */
    REFLECT()
    struct WesternPeltGradeParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "scales" )
        vector<float32> _listScale{}; ///< 0..3 성의 값 배율 넷
    };

    /** @brief `<WesternCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct WesternCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency;
        PROPERTY( Min = 0 )
        int32 _extraHitPenalty{ 1 }; ///< 첫 발 뒤 한 발마다 떨어지는 등급
    };

    /** @brief `<Honor>` 의 값 범위(최소 · 최대 · 시작)입니다. 시작은 범위 안이어야 합니다. */
    REFLECT()
    struct WesternHonorRangeDef
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _min{ -1000 };
        PROPERTY( Min = "_min" )
        int32 _max{ 1000 };
        PROPERTY( Min = "_min", Max = "_max" )
        int32 _start{ 0 };
    };

    /** @brief `<Honor><Tier>` 하나의 경계입니다(효과는 `WesternHonorTierDef`). */
    REFLECT()
    struct WesternHonorTierBoundDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _min{ 0 }; ///< 이 단계가 시작하는 명예 값
    };

    namespace
    {
        struct WesternCatalogInternal
        {
            static constexpr float32 kArrDefaultGradeScale[] = { 0.0f, 0.3f, 0.6f, 1.0f }; ///< 등급별 배율의 기본값(카탈로그 데이터가 덮는다)

            /** @brief `_level` 이 낮은 쪽이 앞인지 반환합니다(유대 · 데드아이 단계표 정렬용). */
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
                auto [params, bRead] = XMLFields::readProperties<WesternPeltGradeParams>( node, context );
                if ( bRead == false )
                    return false;
                if ( params._listScale.size() != 4 )
                {
                    context.addError( "WesternCatalog.PeltGradeScalesNeedsExactly", "<PeltGrade scales> needs exactly four numbers (0..3 stars)" );
                    return false;
                }
                for ( const float32 scale : params._listScale )
                {
                    if ( scale < 0.0f )
                    {
                        context.addError( "WesternCatalog.PeltGradeScalesNegative", "<PeltGrade scales> must not be negative" );
                        return false;
                    }
                }
                outListScale = std::move( params._listScale );
                return true;
            }
        };
    } // namespace

    WesternCatalog::WesternCatalog()
        : _honorActionCatalog{}
        , _listHonorTier{}
        , _listGradeScale{}
        , _honorReputation{}
        , _bondCurve{}
        , _extraHitPenalty{ 1 }
        , _law{} // 화폐는 루트 `currency` 가 필수다(WesternCatalogRootDef)
    {
        _listGradeScale.assign( std::begin( WesternCatalogInternal::kArrDefaultGradeScale ), std::end( WesternCatalogInternal::kArrDefaultGradeScale ) );
    }

    const WesternHonorTierDef* WesternCatalog::findHonorTier( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&WesternHonorTierDef::_name>( _listHonorTier, name );
    }

    const WesternSlowAimLevelDef* WesternCatalog::findSlowAimLevel( int32 level ) const
    {
        return WesternCatalogInternal::findHighestAtOrBelow( _listSlowAimLevel, level );
    }

    int32 WesternCatalog::findSlowAimLevelForHuntCount( int32 huntCount ) const
    {
        int32 level = 0;
        for ( const WesternSlowAimLevelDef& def : _listSlowAimLevel )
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
        if ( bFragmentRead && _listSize.empty() ) // 구분자만 적으면 맞는 크기가 하나도 없는 무기가 된다
        {
            context.addError( "WesternCatalog.HuntWeaponSizesEmpty", "<HuntWeapon sizes> is empty (Small, Medium, Large)" );
            return false;
        }
        return bFragmentRead;
    }

    XMLElementReadResult WesternCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<WesternCatalogRootDef>( context );
        if ( bRootDefRead )
        {
            _law.setCurrency( rootDef._currency );
            _extraHitPenalty = rootDef._extraHitPenalty;
        }
        using Element                          = XMLCatalogElement<WesternCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&WesternCatalog::loadPursuit>( "Pursuit" ),
            Element::of<&WesternCatalog::loadHonor>( "Honor" ),
            Element::of<&WesternCatalog::loadPeltGrade>( "PeltGrade" ),
            Element::of<&WesternCatalog::loadCrime>( "Crime" ),
            Element::of<&WesternCatalog::loadRegion>( "Region" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );

        _law.finishLoad( context );
        VectorUtil::sort<SortStability::Stable>( _listBondLevel, WesternCatalogInternal::isLowerLevel<WesternBondLevelDef> );
        VectorUtil::sort<SortStability::Stable>( _listSlowAimLevel, WesternCatalogInternal::isLowerLevel<WesternSlowAimLevelDef> );
        for ( size_t deadEyeIndex = 1; deadEyeIndex < _listSlowAimLevel.size(); ++deadEyeIndex )
        {
            if ( _listSlowAimLevel[deadEyeIndex]._huntCount < _listSlowAimLevel[deadEyeIndex - 1]._huntCount )
                context.addError( "WesternCatalog.SlowAimHuntsFalling", "<SlowAim level=\"%#\"> hunts must not be below the previous level's", _listSlowAimLevel[deadEyeIndex]._level );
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
        { return *lhs._minValue < *rhs._minValue; } );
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

    SW_STATIC_REGISTRATION( ItemFragmentRegistration, WesternFood, ItemFragmentRegistration::of<WesternFoodFragment>() );
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, WesternClothing, ItemFragmentRegistration::of<WesternClothingFragment>() );
    SW_STATIC_REGISTRATION( ItemFragmentRegistration, WesternHuntWeapon, ItemFragmentRegistration::of<WesternHuntWeaponFragment>() );

    /** @brief `WesternCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Western, WesternCatalog, SW_KIT_API, WesternCatalog::kAssetType.withLoader( AssetTypeLoader::of<WesternCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "WesternCatalog.cpp.gen.inl"
