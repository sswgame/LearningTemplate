#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 거리 분류 하나의 보정입니다(`<Class id="Near"><Modifier melee="1.2" shot="0.9"/></Class>`). 이름은 `MechCatalog::kArrClassModifierName` 이다. */
    REFLECT()
    struct MechClassDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "id" )
        MechRangeClass _rangeClass{ MechRangeClass::Mid };
        PROPERTY( Name = "Modifier" )
        StatBlock _modifier{};
    };

    /** @brief 루트 `<MechCatalog>` 의 속성입니다. */
    REFLECT()
    struct MechCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _deckCostLimit{ 0 }; ///< 0이면 제한 없음
    };

    namespace
    {
        /** @brief 형태 @p mode 의 무기마다 종류가 요구하는 칸을 봅니다. Melee 는 `range` 를, Special 은 `projectile` 을 적어야 합니다(종류에 따라 다른 기본값을 두지 않는다). */
        [[nodiscard]] bool validateMechWeapons( const MechModeDef& mode, ValidationContext& context )
        {
            bool bValid = true;
            for ( const MechWeaponSlotDef& slot : mode._listWeapon )
            {
                if ( slot._type == MechWeaponType::Melee && slot._range.has_value() == false )
                {
                    context.addError( "MechCatalog.WeaponIdTypeMelee", "<Weapon id=\"%#\"> of type Melee needs range=\"...\"", slot._id.c_str() );
                    bValid = false;
                }
                if ( slot._type == MechWeaponType::Special && slot._projectileID.empty() )
                {
                    context.addError( "MechCatalog.SpecialNeedsProjectile", "<Weapon id=\"%#\"> of type Special needs projectile=\"...\" (a ProjectileCatalog id)", slot._id.c_str() );
                    bValid = false;
                }
            }
            return bValid;
        }
    } // namespace

    int32 MechDef::computeSlotOffset( int32 mode ) const
    {
        int32 offset = 0;
        for ( int32 index = 0; index < mode && index < static_cast<int32>( _listMode.size() ); ++index )
        {
            offset += static_cast<int32>( _listMode[static_cast<size_t>( index )]._listWeapon.size() );
        }
        return offset;
    }

    int32 MechDef::computeSlotCount() const
    {
        return computeSlotOffset( static_cast<int32>( _listMode.size() ) );
    }

    const MechWeaponSlotDef* MechDef::findSlot( int32 slotIndex ) const
    {
        int32 offset = 0;
        for ( const MechModeDef& mode : _listMode )
        {
            const int32 count = static_cast<int32>( mode._listWeapon.size() );
            if ( 0 <= slotIndex - offset && slotIndex - offset < count )
                return &mode._listWeapon[static_cast<size_t>( slotIndex - offset )];
            offset += count;
        }
        return nullptr;
    }

    MechCatalog::MechCatalog()
        : _catalogMech{}
        , _catalogSkill{}
        , _catalogLivery{}
        , _arrClassModifier{}
        , _deckCostLimit{ 0 }
    {
    }

    void MechCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        if ( build::kWithClientCode == false )
            return;
        for ( const LiveryDef& livery : getLiveries() )
        {
            if ( livery._decalPrefab.empty() == false )
                inoutListPath.push_back( livery._decalPrefab.path() );
        }
    }

    XMLElementReadResult MechCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        // 루트가 틀리면 파일을 읽지 않는다 — 코스트 상한이 "제한 없음" 으로 남은 채 판이 열리지 않게 한다.
        auto [rootDef, bRootDefRead] = root.readProperties<MechCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        _deckCostLimit = rootDef._deckCostLimit;

        using Element                          = XMLCatalogElement<MechCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&MechCatalog::loadMech>( "Mech" ),
            Element::of<&MechCatalog::loadClass>( "Class" ).uncounted(),
            Element::of<&MechCatalog::loadSkill>( "Skill" ).uncounted(),
            Element::of<&MechCatalog::loadLivery>( "Livery" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool MechCatalog::loadClass( const XMLNode& node, ValidationContext& context )
    {
        const auto [def, bDefRead] = XMLFields::readProperties<MechClassDef>( node, context );
        if ( bDefRead == false || def._modifier.validateNames( MechCatalog::kArrClassModifierName, "Class", context ) == false )
            return false;
        if ( _arrClassModifier[def._rangeClass].getValues().empty() == false )
        {
            context.addError( "MechCatalog.DuplicateClass", "<Class id=\"%#\"> is written twice", EnumNameCache::getEnumName( def._rangeClass ) );
            return false;
        }
        _arrClassModifier[def._rangeClass] = def._modifier;
        return true;
    }

    bool MechCatalog::loadMech( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<MechDef>( node, context );
        if ( def._listMode.empty() )
        {
            MechModeDef mode;
            mode._id         = hashed_string( "default" );
            mode._speed      = def._singleModeSpeed.value_or( mode._speed );
            mode._listWeapon = std::move( def._listSingleModeWeapon );
            def._listMode.push_back( std::move( mode ) );
        }
        else
        {
            if ( def._singleModeSpeed.has_value() )
            {
                context.addError( "MechCatalog.MechIdSpeedBelongs", "<Mech id=\"%#\" speed> belongs to each <Mode> when the mech has modes", def._id.c_str() );
                bValid = false;
            }
            if ( def._listSingleModeWeapon.empty() == false )
            {
                context.addError( "MechCatalog.MechWeaponOutsideMode", "<Mech id=\"%#\"> has a <Weapon> outside its <Mode> - it would be dropped", def._id.c_str() );
                bValid = false;
            }
        }
        for ( const MechModeDef& mode : def._listMode )
        {
            bValid = validateMechWeapons( mode, context ) && bValid;
        }
        if ( bValid == false )
        {
            context.addError( "MechCatalog.MechIdErrorsNot", "<Mech id=\"%#\"> has errors - not added", def._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( def, context, _catalogMech );
    }

    bool MechCatalog::loadLivery( const XMLNode& node, ValidationContext& context )
    {
        auto [livery, bLiveryRead] = XMLFields::readProperties<LiveryDef>( node, context );
        return bLiveryRead && GameDataXML::addUnique( livery, context, _catalogLivery );
    }

    bool MechCatalog::loadSkill( const XMLNode& node, ValidationContext& context )
    {
        auto [skill, bSkillRead] = XMLFields::readProperties<MechSkillDef>( node, context );
        if ( bSkillRead == false )
            return false;
        if ( skill._modifier.validateNames( MechCatalog::kArrSkillModifierName, skill._id.c_str(), context ) == false )
            return false;
        return GameDataXML::addUnique( skill, context, _catalogSkill );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MechCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( MechCatalog, MechCatalog, SW_KIT_API, MechCatalog::kAssetType.withLoader( AssetTypeLoader::of<MechCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "MechCatalog.cpp.gen.inl"
