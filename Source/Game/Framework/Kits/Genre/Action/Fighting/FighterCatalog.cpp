#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 카탈로그 루트(`<FighterCatalog buttons planar>`)의 칸입니다. */
    REFLECT()
    struct FighterCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _buttons{}; ///< 커맨드 글의 버튼 이름(쉼표로 가른다). 적지 않으면 기본 이름
        PROPERTY()
        bool _bPlanar{ false }; ///< 이 카탈로그의 캐릭터는 평면 2D 다(`FighterDef::_bPlanar`). 기본은 횡이동이 있는 3D
    };

    namespace
    {
        struct FighterCatalogInternal
        {
            /** @brief 반드시 적는 커맨드 칸 @p notation(@p def 의 PROPERTY)을 읽습니다. 없거나 읽지 못하면 오류입니다. */
            template <typename TDef>
            [[nodiscard]] static bool readRequiredCommand( const InputCommandParser& parser, const XMLNode& node, const TDef& def, const hashed_string& id,
                                                           const string& notation, ValidationContext& context, InputCommand& outCommand )
            {
                if ( notation.empty() == false && parser.parse( notation, outCommand ) )
                    return true;
                context.addError( "FighterCatalog.IdNeedsReadableCommand", "<%# id=\"%#\"> needs a readable %#=\"...\" command", node.getName(), id.c_str(),
                                  XMLFields::getFieldAttributeName( def, notation ).c_str() );
                return false;
            }

            static void addStance( FighterDef& fighter, const hashed_string& stance )
            {
                if ( stance.empty() )
                    return;
                (void)VectorUtil::addUnique( fighter._listStance, stance );
            }

            /** @brief `<Move>` 하나를 읽습니다. 틀린 칸은 @p context 의 오류이고 결과가 무효입니다. */
            [[nodiscard]] static PropertyReadResult<FighterMove> readMove( const XMLNode& node, const InputCommandParser& parser, ValidationContext& context )
            {
                PropertyReadResult<FighterMove> result = XMLFields::readProperties<FighterMove>( node, context );
                FighterMove&                    move   = result._value;
                bool&                           bValid = result._bValid;
                const bool                      bRead  = bValid; // 칸 읽기의 결과(모르는 자세 이름은 여기서 이미 오류다)
                if ( move._id.empty() )
                    return result; // 빈 id 는 필수 칸 읽기가 오류로 적었다
                const utf8* const pMoveID = move._id.c_str();
                bValid                    = move.resolveFrameRanges( context ) && bValid;
                bValid                    = readRequiredCommand( parser, node, move, move._id, move._commandNotation, context, move._command ) && bValid;
                move._command._id         = move._id;
                move._command._priority   = move._commandPriority;
                move._command._maxGap     = move._commandMaxGap;
                // 구분자만 적은 목록만 따로 거절한다. 읽지 못한 이름이 있으면 목록 칸 읽기가 비워 두고 그 이름으로 이미 알렸다.
                if ( bRead && move._listFrom.empty() )
                {
                    context.addError( "FighterCatalog.MoveFromEmpty", "move '%#' has an empty from list (Standing, Crouching, Airborne, Stance)", pMoveID );
                    bValid = false;
                }
                if ( move._stance.empty() == false )
                    move._listFrom = { FighterPosture::Stance };
                // 투사체는 첫 판정 상자가 첫 지속 프레임에 몸을 떠난다 — 상자가 없거나, 첫 프레임이 곧 지속이거나(쏠 프레임이 없다), 잡기면 쏠 수 없다.
                const bool bFires         = move._listHitbox.empty() == false && move._startup > 1 && move._height != AttackHeight::Throw;
                const bool bHalfWritten   = move.isProjectile() != ( move._projectileFrames > 0 );
                const bool bBadProjectile = bHalfWritten || ( move.isProjectile() && bFires == false );
                if ( bBadProjectile )
                {
                    context.addError( "FighterCatalog.MoveBadProjectile", "기술 '%#' 은 투사체로 쓸 수 없다 - projectileSpeed 와 projectileFrames 를 함께 적고, 판정 상자 하나 이상 · 발생 2 프레임 이상 · 잡기 아님이어야 한다", pMoveID );
                    bValid = false;
                }
                const string& breakButtons = move._breakButtonsNotation;
                if ( breakButtons.empty() == false )
                {
                    InputCommand breakCommand;
                    if ( parser.parse( breakButtons, breakCommand ) && breakCommand._listStep.size() == 1 )
                    {
                        move._breakButtons = breakCommand._listStep[0]._buttons;
                    }
                    else
                    {
                        context.addError( "FighterCatalog.MoveUnreadableBreakButtonsOne", "move '%#' has unreadable breakButtons '%#' (one step such as \"1\" or \"1+2\")", pMoveID, breakButtons.c_str() );
                        bValid = false;
                    }
                }
                return result;
            }

            /** @brief `<Weapon>` 하나를 읽어 @p fighter 에 더합니다. 오류면 false 이고 더하지 않습니다. 진입 기술이 이 캐릭터의 것인지는 참조 표가 본다. */
            [[nodiscard]] static bool readWeapon( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, FighterDef& fighter )
            {
                const auto [weapon, bWeaponRead] = GameDataXML::readDef<FighterWeaponDef>( node, context );
                if ( bWeaponRead == false )
                    return false;
                const bool bStyle = weapon._switchMove.empty(); // 진입 기술이 없는 장비는 대전 앞에서 고르는 스타일이다
                if ( fighter._listWeapon.empty() == false && fighter.isStyleFighter() != bStyle )
                {
                    context.addError( "FighterCatalog.WeaponMixedStyle", "<Weapon id=\"%#\"> mixes styles (no switchMove) and switchable weapons on one fighter", weapon._id.c_str() );
                    return false;
                }
                if ( bStyle == false && fighter.findWeaponEnteredBy( weapon._switchMove ).has_value() )
                {
                    context.addError( "FighterCatalog.WeaponRepeatedSwitchMove", "<Weapon id=\"%#\"> repeats the switchMove of another weapon", weapon._id.c_str() );
                    return false;
                }
                return GameDataXML::addUnique<&FighterWeaponDef::_id>( weapon, node, source, context, fighter._listWeapon, fighter._id.view() );
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // FighterDef
    // ------------------------------------------------------------------------------
    optional<int32> FighterDef::findMoveIndex( const hashed_string& moveID ) const
    {
        for ( size_t index = 0; index < _listMove.size(); ++index )
        {
            if ( _listMove[index]._id == moveID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    optional<int32> FighterDef::findStanceIndex( const hashed_string& stance ) const
    {
        return VectorUtil::findIndex<int32>( _listStance, stance );
    }

    optional<int32> FighterDef::findWeaponEnteredBy( const hashed_string& moveID ) const
    {
        for ( size_t index = 0; index < _listWeapon.size(); ++index )
        {
            if ( _listWeapon[index]._switchMove == moveID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    bool FighterDef::allowsWeaponMove( int32 weaponIndex, const FighterMove& move, bool bSwitchReady ) const
    {
        const optional<int32> entered = findWeaponEnteredBy( move._id );
        if ( entered.has_value() )
            return *entered != weaponIndex && bSwitchReady;
        if ( move._weapon.empty() )
            return true;
        const FighterWeaponDef* const pWeapon = VectorUtil::findAt( _listWeapon, weaponIndex );
        return pWeapon != nullptr && pWeapon->_id == move._weapon;
    }

    // ------------------------------------------------------------------------------
    // FighterCatalog
    // ------------------------------------------------------------------------------
    FighterCatalog::FighterCatalog() = default;

    expected<int32> FighterCatalog::addFighter( const FighterDef& fighter )
    {
        FighterDef copy = fighter;
        for ( const FighterMove& move : fighter._listMove )
        {
            FighterCatalogInternal::addStance( copy, move._stance );
        }
        for ( const FighterMove& move : fighter._listMove )
        {
            FighterCatalogInternal::addStance( copy, move._enterStance );
        }
        return tryAdd( copy );
    }

    const FighterStageDef* FighterCatalog::findStage( const hashed_string& id ) const
    {
        return VectorUtil::findIf( _listStage, [&id]( const FighterStageDef& stage )
        { return stage._id == id; } );
    }

    XMLElementReadResult FighterCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [params, bParamsRead] = root.readProperties<FighterCatalogRootParams>( context, &XMLFields::isChildReadByCaller );
        if ( bParamsRead == false )
            return XMLElementReadResult::makeFailed();
        InputCommandParser parser;
        if ( params._buttons.empty() == false && parser.setButtonNames( params._buttons ) == false )
        {
            context.addError( "FighterCatalog.ButtonNamesRefused", "buttons=\"%#\" needs 1 to 16 distinct names - a command naming a button past the 16th would match any input",
                              params._buttons.c_str() );
            return XMLElementReadResult::makeFailed();
        }

        /** 표의 줄은 ( node, context ) 만 받으므로 문맥을 든 읽는 쪽을 둔다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. */
        struct FighterElementReader
        {
            FighterCatalog&           _catalog;
            const InputCommandParser& _parser;
            const XMLSourceText&      _source;
            bool                      _bPlanar{ false }; ///< 루트의 `planar`

            bool loadFighter( const XMLNode& node, ValidationContext& context )
            {
                using Internal = FighterCatalogInternal;
                // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
                // 캐릭터 하나의 판정은 문맥에 적고 캐릭터를 끝내는 자리에서 낸다.
                auto [fighter, bValid] = XMLFields::readProperties<FighterDef>( node, context, nullptr, &XMLFields::isChildReadByCaller );
                // 자식은 아래에서 손으로 읽는다 — 겹친 id 오류에 뒤 줄의 원문 줄 번호를 달려면 그 줄의 원소가 필요하다(`GameDataXML::addUnique`).
                static constexpr const utf8* kArrChildName[] = { MoveCatalog::kMoveElement, "Weapon" };
                bValid                                       = node.reportUnknownChildren( kArrChildName, context ) && bValid;
                fighter._bPlanar                             = _bPlanar;
                const bool bPlaneCommandWritten =
                    fighter._sidestepUpNotation.empty() == false || fighter._sidestepDownNotation.empty() == false || fighter._jumpNotation.empty() == false;
                if ( _bPlanar == false )
                {
                    bValid = Internal::readRequiredCommand( _parser, node, fighter, fighter._id, fighter._sidestepUpNotation, context, fighter._sidestepUp ) && bValid;
                    bValid = Internal::readRequiredCommand( _parser, node, fighter, fighter._id, fighter._sidestepDownNotation, context, fighter._sidestepDown ) && bValid;
                    bValid = Internal::readRequiredCommand( _parser, node, fighter, fighter._id, fighter._jumpNotation, context, fighter._jump ) && bValid;
                }
                else if ( bPlaneCommandWritten )
                {
                    // 평면에는 횡이동이 없고 위 방향이 점프다. 적은 커맨드는 쓰이지 않으므로 받지 않는다.
                    context.addError( "FighterCatalog.PlanarFighterTakesNoPlaneCommand", "평면 카탈로그의 <Fighter id=\"%#\"> 는 sidestep · sidestepDown · jump 를 적지 않는다", fighter._id.c_str() );
                    bValid = false;
                }
                const bool bAirDashWritten = fighter._airDashes > 0 || fighter._airDashNotation.empty() == false;
                if ( bAirDashWritten )
                    bValid = Internal::readRequiredCommand( _parser, node, fighter, fighter._id, fighter._airDashNotation, context, fighter._airDash ) && bValid;
                if ( bValid == false )
                {
                    context.addError( "FighterCatalog.FighterIdErrorsNot", "<Fighter id=\"%#\"> has errors - not added", fighter._id.c_str() );
                    return false;
                }
                // 기술은 끝까지 읽어 틀린 것을 한 번에 다 알린다. 하나라도 틀리면 캐릭터를 넣지 않는다(빠진 기술로 대전이 열리지 않게).
                bool bMovesRead = true;
                for ( const XMLNode child : node.children( MoveCatalog::kMoveElement ) )
                {
                    const auto [move, bMoveRead] = Internal::readMove( child, _parser, context );
                    bMovesRead                   = bMoveRead && GameDataXML::addUnique<&FighterMove::_id>( move, child, _source, context, fighter._listMove, fighter._id.view() ) && bMovesRead;
                }
                if ( bMovesRead == false )
                {
                    context.addError( "FighterCatalog.FighterMoveNotRead", "fighter '%#' has a move that was not read - not added", fighter._id.c_str() );
                    return false;
                }
                bool bWeaponsRead = true;
                for ( const XMLNode child : node.children( "Weapon" ) )
                {
                    bWeaponsRead = Internal::readWeapon( child, _source, context, fighter ) && bWeaponsRead;
                }
                if ( bWeaponsRead == false )
                {
                    context.addError( "FighterCatalog.FighterWeaponNotRead", "fighter '%#' has a weapon that was not read - not added", fighter._id.c_str() );
                    return false;
                }
                if ( fighter._listMove.empty() )
                    context.addWarning( "FighterCatalog.FighterNoUsableMove", "fighter '%#' has no usable <Move>", fighter._id.c_str() );
                return GameDataXML::validateAdded( _catalog.addFighter( fighter ), context );
            }

            bool loadStage( const XMLNode& node, ValidationContext& context )
            {
                auto [stage, bValid] = XMLFields::readProperties<FighterStageDef>( node, context );
                if ( bValid == false )
                    return false;
                if ( _catalog.findStage( stage._id ) != nullptr )
                {
                    context.addError( "FighterCatalog.StageTwice", "<Stage id=\"%#\"> is defined twice", stage._id.c_str() );
                    return false;
                }
                _catalog._listStage.push_back( stage );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<FighterElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&FighterElementReader::loadFighter>( FighterCatalog::kFighterElement ),
            Element::of<&FighterElementReader::loadStage>( "Stage" ),
        };
        FighterElementReader reader{ *this, parser, root.getSource(), params._bPlanar };
        return XMLCatalogLoader::readInDocumentOrder( reader, root, context, kArrElement );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<FighterCatalog>::load`). 접미사(`.fighters.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( FighterCatalog, FighterCatalog, SW_KIT_API, FighterCatalog::kAssetType.withLoader( AssetTypeLoader::of<FighterCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "FighterCatalog.cpp.gen.inl"
