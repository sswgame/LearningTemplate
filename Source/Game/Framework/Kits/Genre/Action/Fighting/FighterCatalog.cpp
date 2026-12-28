#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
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
                (void)VectorUtil::addUnique( fighter._stances, stance );
            }

            /** @brief `<Move>` 하나를 읽습니다. 오류면 false 이고 @p outMove 를 쓰지 않습니다. */
            [[nodiscard]] static bool readMove( const XMLNode& node, const InputCommandParser& parser, const MoveCatalog& moveCatalog, ValidationContext& context,
                                                FighterMove& outMove )
            {
                auto [move, bValid] = XMLFields::readProperties<FighterMove>( node, context );
                const bool bRead    = bValid; // 칸 읽기의 결과(모르는 자세 이름은 여기서 이미 오류다)
                if ( move._moveID.empty() )
                    return false;
                const utf8* const               pMoveID = move._moveID.c_str();
                const CatalogKey<MoveFrameData> frameKey{ move._framesID.empty() ? move._moveID : move._framesID };
                const MoveFrameData*            pFrame = moveCatalog.find( frameKey );
                if ( pFrame == nullptr )
                {
                    context.addError( "FighterCatalog.MoveNoFrameData", "move '%#' has no frame data in the MoveCatalog", pMoveID );
                    return false;
                }
                move._frame             = *pFrame;
                move._frame._id         = move._moveID;
                bValid                  = readRequiredCommand( parser, node, move, move._moveID, move._commandNotation, context, move._command ) && bValid;
                move._command._id       = move._frame._id;
                move._command._priority = move._commandPriority;
                move._command._maxGap   = move._commandMaxGap;
                // 구분자만 적은 목록만 따로 거절한다. 읽지 못한 이름이 있으면 목록 칸 읽기가 비워 두고 그 이름으로 이미 알렸다.
                if ( bRead && move._fromList.empty() )
                {
                    context.addError( "FighterCatalog.MoveFromEmpty", "move '%#' has an empty from list (Standing, Crouching, Airborne, Stance)", pMoveID );
                    bValid = false;
                }
                if ( move._stance.empty() == false )
                    move._fromList = { FighterPosture::Stance };
                // 투사체는 첫 판정 상자가 첫 지속 프레임에 몸을 떠난다 — 상자가 없거나, 첫 프레임이 곧 지속이거나(쏠 프레임이 없다), 잡기면 쏠 수 없다.
                const bool bFires         = move._frame._hitboxes.empty() == false && move._frame._startup > 1 && move._frame._height != AttackHeight::Throw;
                const bool bHalfWritten   = move.isProjectile() != ( move._projectileFrames > 0 );
                const bool bBadProjectile = bHalfWritten || ( move.isProjectile() && bFires == false );
                if ( bBadProjectile )
                {
                    context.addError( "FighterCatalog.MoveBadProjectile", "기술 '%#' 은 투사체로 쓸 수 없다 - projectileSpeed 와 projectileFrames 를 함께 적고, 프레임 데이터는 판정 상자 하나 이상 · 발생 2 프레임 이상 · 잡기 아님이어야 한다", pMoveID );
                    bValid = false;
                }
                const string& breakButtons = move._breakButtonsNotation;
                if ( breakButtons.empty() == false )
                {
                    InputCommand breakCommand;
                    if ( parser.parse( breakButtons, breakCommand ) && breakCommand._steps.size() == 1 )
                    {
                        move._breakButtons = breakCommand._steps[0]._buttons;
                    }
                    else
                    {
                        context.addError( "FighterCatalog.MoveUnreadableBreakButtonsOne", "move '%#' has unreadable breakButtons '%#' (one step such as \"1\" or \"1+2\")", pMoveID, breakButtons.c_str() );
                        bValid = false;
                    }
                }
                if ( bValid == false )
                    return false;
                outMove = move;
                return true;
            }

            /** @brief `<Weapon combo>` 하나를 읽어 @p fighter 에 더합니다. 기술을 다 읽은 뒤에 부릅니다. 오류면 false 이고 더하지 않습니다. */
            [[nodiscard]] static bool readWeapon( const XMLNode& node, const MoveCatalog& moveCatalog, ValidationContext& context, FighterDef& fighter )
            {
                const auto [weapon, bWeaponRead] = XMLFields::readProperties<FighterWeaponParams>( node, context );
                if ( bWeaponRead == false )
                    return false;
                const string_view         comboID = weapon._combo.view();
                const MoveComboDef* const pCombo  = moveCatalog.findCombo( weapon._combo );
                if ( pCombo == nullptr )
                {
                    context.addError( "FighterCatalog.WeaponUnknownCombo", "<Weapon combo=\"%#\"> names no <Combo> of the MoveCatalog", comboID );
                    return false;
                }
                const bool bStyle = pCombo->_switchMove.empty(); // 진입 기술이 없는 콤보는 대전 앞에서 고르는 스타일이다
                if ( fighter._weapons.empty() == false && fighter.isStyleFighter() != bStyle )
                {
                    context.addError( "FighterCatalog.WeaponMixedStyle", "<Weapon combo=\"%#\"> mixes styles (no switchMove) and switchable weapons on one fighter", comboID );
                    return false;
                }
                vector<hashed_string> names = pCombo->_moves;
                if ( bStyle == false )
                    names.push_back( pCombo->_switchMove );
                for ( const hashed_string& moveID : names )
                {
                    if ( fighter.findMoveIndex( moveID ).has_value() )
                        continue;
                    context.addError( "FighterCatalog.WeaponMoveNotOwned", "<Weapon combo=\"%#\"> names move '%#' that the fighter has no <Move> for", comboID, moveID.c_str() );
                    return false;
                }
                if ( bStyle == false && fighter.findWeaponEnteredBy( pCombo->_switchMove ).has_value() )
                {
                    context.addError( "FighterCatalog.WeaponRepeatedSwitchMove", "<Weapon combo=\"%#\"> repeats the switchMove of another weapon", comboID );
                    return false;
                }
                fighter._weapons.push_back( *pCombo );
                return true;
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // FighterDef
    // ------------------------------------------------------------------------------
    optional<int32> FighterDef::findMoveIndex( const hashed_string& moveID ) const
    {
        for ( size_t index = 0; index < _moves.size(); ++index )
        {
            if ( _moves[index]._frame._id == moveID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    optional<int32> FighterDef::findStanceIndex( const hashed_string& stance ) const
    {
        return VectorUtil::findIndex<int32>( _stances, stance );
    }

    optional<int32> FighterDef::findWeaponEnteredBy( const hashed_string& moveID ) const
    {
        for ( size_t index = 0; index < _weapons.size(); ++index )
        {
            if ( _weapons[index]._switchMove == moveID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    bool FighterDef::allowsWeaponMove( int32 weaponIndex, const hashed_string& moveID, bool bSwitchReady ) const
    {
        const optional<int32> entered = findWeaponEnteredBy( moveID );
        if ( entered.has_value() )
            return *entered != weaponIndex && bSwitchReady;
        bool bAnyWeaponOwns = false;
        for ( size_t index = 0; index < _weapons.size(); ++index )
        {
            if ( VectorUtil::contains( _weapons[index]._moves, moveID ) == false )
                continue;
            if ( static_cast<int32>( index ) == weaponIndex )
                return true;
            bAnyWeaponOwns = true;
        }
        return bAnyWeaponOwns == false;
    }

    // ------------------------------------------------------------------------------
    // FighterCatalog
    // ------------------------------------------------------------------------------
    FighterCatalog::FighterCatalog() = default;

    bool FighterCatalog::loadFromAsset( const AssetID& assetID )
    {
        return GameDataXML::loadFromAsset( *this, &FighterCatalog::loadFileRoot, assetID, "FighterCatalog" );
    }

    XMLElementReadResult FighterCatalog::loadFileRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 기반 기술 카탈로그는 데이터가 정한다 — 공유 캐시는 경로만으로 나눠 주므로 호출하는 쪽의 문맥을 받을 수 없다(작물의 계절과 같은 규칙).
        auto [params, bParamsRead] = root.readProperties<FighterCatalogRootParams>( context );
        if ( bParamsRead == false )
            return XMLElementReadResult::makeFailed();
        const string& movesPath = params._moves.path();
        if ( movesPath.empty() )
        {
            context.addError( "FighterCatalog.FileNeedsMoves", "<FighterCatalog> read from a file needs moves=\"<move catalog>\"" );
            return XMLElementReadResult::makeFailed();
        }
        const shared_ptr<const MoveCatalog> pMoves = SharedAssetCache<MoveCatalog>::load( movesPath ).snapshot();
        if ( pMoves == nullptr )
        {
            context.addError( "FighterCatalog.MovesCouldNot", "the move catalog '%#' could not be read", movesPath );
            return XMLElementReadResult::makeFailed();
        }
        return loadRoot( root, *pMoves, context ); // 프레임 데이터는 기술마다 복사해 온다 — 기반을 쥐지 않는다
    }

    bool FighterCatalog::loadFromDetachedText( string_view xmlText, const MoveCatalog& moveCatalog, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &FighterCatalog::loadRoot, moveCatalog, xmlText, sourceName, "FighterCatalog" );
    }

    expected<int32> FighterCatalog::addFighter( const FighterDef& fighter )
    {
        FighterDef copy = fighter;
        for ( const FighterMove& move : fighter._moves )
        {
            FighterCatalogInternal::addStance( copy, move._stance );
        }
        for ( const FighterMove& move : fighter._moves )
        {
            FighterCatalogInternal::addStance( copy, move._enterStance );
        }
        return tryAdd( copy );
    }

    const FighterStageDef* FighterCatalog::findStage( const hashed_string& id ) const
    {
        return VectorUtil::findIf( _stages, [&id]( const FighterStageDef& stage )
        { return stage._id == id; } );
    }

    XMLElementReadResult FighterCatalog::loadRoot( const XMLCatalogRoot& root, const MoveCatalog& moveCatalog, ValidationContext& context )
    {
        auto [params, bParamsRead] = root.readProperties<FighterCatalogRootParams>( context );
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
            const MoveCatalog&        _moveCatalog;
            const InputCommandParser& _parser;
            bool                      _bPlanar{ false }; ///< 루트의 `planar`

            bool loadFighter( const XMLNode& node, ValidationContext& context )
            {
                using Internal = FighterCatalogInternal;
                // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
                // 캐릭터 하나의 판정은 문맥에 적고 캐릭터를 끝내는 자리에서 낸다.
                auto [fighter, bValid] = XMLFields::readProperties<FighterDef>( node, context );
                fighter._bPlanar       = _bPlanar;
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
                for ( const XMLNode child : node.children( "Move" ) )
                {
                    FighterMove move;
                    if ( Internal::readMove( child, _parser, _moveCatalog, context, move ) )
                        fighter._moves.push_back( move );
                    else
                        bMovesRead = false;
                }
                if ( bMovesRead == false )
                {
                    context.addError( "FighterCatalog.FighterMoveNotRead", "fighter '%#' has a move that was not read - not added", fighter._id.c_str() );
                    return false;
                }
                bool bWeaponsRead = true;
                for ( const XMLNode child : node.children( "Weapon" ) )
                {
                    bWeaponsRead = Internal::readWeapon( child, _moveCatalog, context, fighter ) && bWeaponsRead;
                }
                if ( bWeaponsRead == false )
                {
                    context.addError( "FighterCatalog.FighterWeaponNotRead", "fighter '%#' has a weapon that was not read - not added", fighter._id.c_str() );
                    return false;
                }
                if ( fighter._moves.empty() )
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
                _catalog._stages.push_back( stage );
                return true;
            }
        };
        using Element                        = XMLCatalogElement<FighterElementReader>;
        static constexpr Element kElements[] = {
            Element::of<&FighterElementReader::loadFighter>( "Fighter" ),
            Element::of<&FighterElementReader::loadStage>( "Stage" ),
        };
        FighterElementReader reader{ *this, moveCatalog, parser, params._bPlanar };
        return XMLCatalogLoader::readInDocumentOrder( reader, root, context, kElements );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<FighterCatalog>::load`). 접미사(`.fighters.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( FighterCatalog, FighterCatalog, SW_KIT_API, FighterCatalog::kAssetType.withLoader( AssetTypeLoader::of<FighterCatalog>( MemoryTag::Game ) ) );
} // namespace sw
