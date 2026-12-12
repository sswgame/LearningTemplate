#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FighterCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct FighterCatalogInternal
        {
            /** @brief "Standing,Crouching,Airborne,Stance" 를 비트로 읽습니다. 문자열이 비면 @p inoutMask 를 그대로 둡니다(스키마 초기값). 모르는 낱말은 오류입니다. */
            [[nodiscard]] static bool readPostureMask( string_view text, ValidationContext& context, const hashed_string& moveID, uint8& inoutMask )
            {
                if ( text.empty() )
                    return true;
                uint8 mask   = 0;
                bool  bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    if ( StringUtil::equals( token, "Standing" ) )
                    {
                        mask = static_cast<uint8>( mask | ( 1u << static_cast<uint32>( FighterPosture::Standing ) ) );
                    }
                    else if ( StringUtil::equals( token, "Crouching" ) )
                    {
                        mask = static_cast<uint8>( mask | ( 1u << static_cast<uint32>( FighterPosture::Crouching ) ) );
                    }
                    else if ( StringUtil::equals( token, "Airborne" ) )
                    {
                        mask = static_cast<uint8>( mask | ( 1u << static_cast<uint32>( FighterPosture::Airborne ) ) );
                    }
                    else if ( StringUtil::equals( token, "Stance" ) )
                    {
                        mask = static_cast<uint8>( mask | ( 1u << static_cast<uint32>( FighterPosture::Stance ) ) );
                    }
                    else
                    {
                        context.addError( "FighterCatalog.MoveUnknownPostureStanding", "move '%#' has an unknown posture '%#' (Standing, Crouching, Airborne, Stance)", moveID.c_str(), string( token ) );
                        bValid = false;
                    }
                } );
                if ( bValid )
                    inoutMask = mask;
                return bValid;
            }

            /** @brief 반드시 적는 커맨드 속성 @p pName 을 읽습니다. 없거나 읽지 못하면 오류입니다. */
            [[nodiscard]] static bool readRequiredCommand( const InputCommandParser& parser, const XMLNode& node, const utf8* pName, ValidationContext& context,
                                                           InputCommand& outCommand )
            {
                const string_view notation = node.getAttributeText( pName );
                if ( notation.empty() == false && parser.parse( notation, outCommand ) )
                    return true;
                context.addError( "FighterCatalog.IdNeedsReadableCommand", "<%# id=\"%#\"> needs a readable %#=\"...\" command", node.getName(), node.getAttributeText( "id" ), pName );
                return false;
            }

            static void addStance( FighterDef& fighter, const hashed_string& stance )
            {
                if ( stance.empty() || fighter.findStanceIndex( stance ).has_value() )
                    return;
                fighter._listStance.push_back( stance );
            }

            /** @brief `<Move>` 하나를 읽습니다. 오류면 false 이고 @p outMove 를 쓰지 않습니다. */
            [[nodiscard]] static bool readMove( const XMLNode& node, const InputCommandParser& parser, const MoveCatalog& moveCatalog, ValidationContext& context,
                                                FighterMove& outMove )
            {
                const utf8* pMoveID = XMLReadUtil::findRequiredID( node, context );
                if ( pMoveID == nullptr )
                    return false;
                auto [move, bValid]                      = XMLFields::readProperties<FighterMove>( node, context, { "id", "frames", "command", "priority", "maxGap", "from", "breakButtons" } );
                const string_view               framesID = node.getAttributeText( "frames" );
                const CatalogKey<MoveFrameData> frameKey{ hashed_string( framesID.empty() ? string_view( pMoveID ) : framesID ) };
                const MoveFrameData*            pFrame = moveCatalog.find( frameKey );
                if ( pFrame == nullptr )
                {
                    context.addError( "FighterCatalog.MoveNoFrameData", "move '%#' has no frame data in the MoveCatalog", pMoveID );
                    return false;
                }
                move._frame       = *pFrame;
                move._frame._id   = hashed_string( pMoveID );
                bValid            = readRequiredCommand( parser, node, "command", context, move._command ) && bValid;
                move._command._id = move._frame._id;
                bValid            = node.readAttributeInRange( "priority", Requirement::Optional, 0, MathUtil::kMaxInt32, move._command._priority, context ) && bValid;
                bValid            = node.readAttributeInRange( "maxGap", Requirement::Optional, 1, MathUtil::kMaxInt32, move._command._maxGap, context ) && bValid;
                if ( move._stance.empty() == false )
                    move._postureMask = static_cast<uint8>( 1u << static_cast<uint32>( FighterPosture::Stance ) );
                else
                    bValid = readPostureMask( node.getAttributeText( "from" ), context, move._frame._id, move._postureMask ) && bValid;
                const string_view breakButtons = node.getAttributeText( "breakButtons" );
                if ( breakButtons.empty() == false )
                {
                    InputCommand breakCommand;
                    if ( parser.parse( breakButtons, breakCommand ) && breakCommand._listStep.size() == 1 )
                    {
                        move._breakButtons = breakCommand._listStep[0]._buttons;
                    }
                    else
                    {
                        context.addError( "FighterCatalog.MoveUnreadableBreakButtonsOne", "move '%#' has unreadable breakButtons '%#' (one step such as \"1\" or \"1+2\")", pMoveID, breakButtons );
                        bValid = false;
                    }
                }
                if ( bValid == false )
                    return false;
                outMove = move;
                return true;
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
            if ( _listMove[index]._frame._id == moveID )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    optional<int32> FighterDef::findStanceIndex( const hashed_string& stance ) const
    {
        return VectorUtil::findIndex<int32>( _listStance, stance );
    }

    // ------------------------------------------------------------------------------
    // FighterCatalog
    // ------------------------------------------------------------------------------
    FighterCatalog::FighterCatalog()
    {
    }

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
        const shared_ptr<const MoveCatalog> pMoves = SharedAssetCache<MoveCatalog>::acquire( movesPath ).snapshot();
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

            bool loadFighter( const XMLNode& node, ValidationContext& context )
            {
                using Internal = FighterCatalogInternal;
                // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
                // 캐릭터 하나의 판정은 문맥에 적고 캐릭터를 끝내는 자리에서 낸다.
                auto [fighter, bValid] = XMLFields::readProperties<FighterDef>( node, context, { "sidestep", "sidestepDown", "jump" } );
                bValid                 = Internal::readRequiredCommand( _parser, node, "sidestep", context, fighter._sidestepUp ) && bValid;
                bValid                 = Internal::readRequiredCommand( _parser, node, "sidestepDown", context, fighter._sidestepDown ) && bValid;
                bValid                 = Internal::readRequiredCommand( _parser, node, "jump", context, fighter._jump ) && bValid;
                if ( bValid == false )
                {
                    context.addError( "FighterCatalog.FighterIdErrorsNot", "<Fighter id=\"%#\"> has errors - not added", fighter._id.c_str() );
                    return false;
                }
                // 기술은 끝까지 읽어 틀린 것을 한 번에 다 알린다. 하나라도 틀리면 캐릭터를 넣지 않는다(빠진 기술로 대전이 열리지 않게).
                bool bMovesRead = true;
                for ( XMLNode child = node.findChild( "Move" ); child; child = child.findNextSibling( "Move" ) )
                {
                    FighterMove move;
                    if ( Internal::readMove( child, _parser, _moveCatalog, context, move ) )
                        fighter._listMove.push_back( move );
                    else
                        bMovesRead = false;
                }
                if ( bMovesRead == false )
                {
                    context.addError( "FighterCatalog.FighterMoveNotRead", "fighter '%#' has a move that was not read - not added", fighter._id.c_str() );
                    return false;
                }
                if ( fighter._listMove.empty() )
                    context.addWarning( "FighterCatalog.FighterNoUsableMove", "fighter '%#' has no usable <Move>", fighter._id.c_str() );
                return GameDataXML::isAdded( _catalog.addFighter( fighter ), context );
            }
        };
        using Element                          = XMLCatalogElement<FighterElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&FighterElementReader::loadFighter>( "Fighter" ),
        };
        FighterElementReader reader{ *this, moveCatalog, parser };
        return XMLCatalogLoader::readInDocumentOrder( reader, root, context, kArrElement );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<FighterCatalog>::acquire`). 접미사(`.fighters.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( FighterCatalog, FighterCatalog, SW_KIT_API, FighterCatalog::kAssetType.withLoader( AssetTypeLoader::of<FighterCatalog>( MemoryTag::Game ) ) );
} // namespace sw
