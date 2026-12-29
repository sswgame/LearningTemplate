#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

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
        struct MechCatalogInternal
        {
            /** @brief `<Weapon>` 하나를 읽습니다. Melee 는 `range` 를, Special 은 `projectile` 을 적어야 합니다(종류에 따라 다른 기본값을 두지 않는다). */
            [[nodiscard]] static PropertyReadResult<MechWeaponSlotDef> readWeapon( const XMLNode& node, ValidationContext& context )
            {
                PropertyReadResult<MechWeaponSlotDef> read = XMLFields::readProperties<MechWeaponSlotDef>( node, context );
                const MechWeaponSlotDef&              slot = read._value;
                if ( slot._type == MechWeaponType::Melee && slot._range.has_value() == false )
                {
                    context.addError( "MechCatalog.WeaponIdTypeMelee", "<Weapon id=\"%#\"> of type Melee needs range=\"...\"", slot._id.c_str() );
                    read._bValid = false;
                }
                if ( slot._type == MechWeaponType::Special && slot._projectileID.empty() )
                {
                    context.addError( "MechCatalog.SpecialNeedsProjectile", "<Weapon id=\"%#\"> of type Special needs projectile=\"...\" (a ProjectileCatalog id)", slot._id.c_str() );
                    read._bValid = false;
                }
                return read;
            }

            /** @brief @p parent 아래의 `<Weapon>` 을 모두 읽어 @p inoutMode 의 무기 목록에 붙입니다. 하나라도 오류면 false 이고, 오류인 무기는 넣지 않습니다. */
            [[nodiscard]] static bool readWeapons( const XMLNode& parent, ValidationContext& context, MechModeDef& inoutMode )
            {
                return GameDataXML::readChildrenInto( parent, "Weapon", inoutMode._listWeapon, [&]( const XMLNode& node )
                { return readWeapon( node, context ); } );
            }

            /** @brief `<Mode>` 없이 무기를 바로 단 기체의 형태 "default" 를 읽습니다. 속도는 `<Mech speed>`(@p speed)이고 적지 않으면 형태의 초기값입니다. */
            [[nodiscard]] static bool readDefaultMode( const XMLNode& node, const optional<float32>& speed, ValidationContext& context, MechModeDef& outMode )
            {
                outMode._id    = hashed_string( "default" );
                outMode._speed = speed.value_or( outMode._speed );
                return readWeapons( node, context, outMode );
            }
        };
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

    XMLElementReadResult MechCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        // 루트가 틀리면 파일을 읽지 않는다 — 코스트 상한이 "제한 없음" 으로 남은 채 판이 열리지 않게 한다.
        auto [rootDef, bRootDefRead] = root.readProperties<MechCatalogRootDef>( context );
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
        _arrClassModifier[def._rangeClass] = def._modifier;
        return true;
    }

    bool MechCatalog::loadMech( const XMLNode& node, ValidationContext& context )
    {
        using Internal     = MechCatalogInternal;
        auto [def, bValid] = XMLFields::readProperties<MechDef>( node, context );
        if ( node.findChild( "Mode" ) )
        {
            if ( def._singleModeSpeed.has_value() )
            {
                context.addError( "MechCatalog.MechIdSpeedBelongs", "<Mech id=\"%#\" speed> belongs to each <Mode> when the mech has modes", def._id.c_str() );
                bValid = false;
            }
            if ( node.findChild( "Weapon" ) )
            {
                context.addError( "MechCatalog.MechWeaponOutsideMode", "<Mech id=\"%#\"> has a <Weapon> outside its <Mode> - it would be dropped", def._id.c_str() );
                bValid = false;
            }
            bValid = GameDataXML::readChildrenInto( node, "Mode", def._listMode, [&]( const XMLNode& modeNode )
            {
                PropertyReadResult<MechModeDef> read = XMLFields::readProperties<MechModeDef>( modeNode, context );
                read._bValid                         = Internal::readWeapons( modeNode, context, read._value ) && read._bValid;
                return read;
            } ) && bValid;
        }
        else
        {
            MechModeDef mode;
            bValid = Internal::readDefaultMode( node, def._singleModeSpeed, context, mode ) && bValid;
            def._listMode.push_back( mode );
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
        const XMLNode statNode = node.findChild( "Stats" );
        if ( statNode && skill._modifier.readAttributes( statNode, context ) == false )
            return false;
        if ( skill._modifier.validateNames( MechCatalog::kArrSkillModifierName, skill._id.c_str(), context ) == false )
            return false;
        return GameDataXML::addUnique( skill, context, _catalogSkill );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<MechCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( MechCatalog, MechCatalog, SW_KIT_API, MechCatalog::kAssetType.withLoader( AssetTypeLoader::of<MechCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "MechCatalog.cpp.gen.inl"
