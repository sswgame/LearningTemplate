/**
 * @file ModSessionDevCommands.cpp
 * @brief `ModSession` 의 개발 명령 · 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Config/GameConfig.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSession.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ModSessionDevCommandsInternal
        {
            static constexpr size_t kReplyLineLimit = 200; ///< `mod.read` 답의 글자 수 상한

            static DevCommandResult runStatus( const vector<string>& /*listArgument*/ )
            {
                const ModSession* const pSession = GameInstanceSubsystem::findSubsystem<ModSession>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "mods: no mod session" );
                const ModSetDigest& digest = pSession->getDigest();
                return DevCommandReply::okFormat( "mods: %# active [%#] config %#", digest._listEntry.size(), digest.toText(), digest._configHash );
            }

            static DevCommandResult runRead( const vector<string>& listArgument )
            {
                const expected<string, DevCommandFailure> assetID = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( assetID.has_value() == false )
                    return DevCommandFailure::make( assetID.error() );
                string text;
                if ( XMLReadUtil::readText( AssetID{ *assetID }, text ) == false ) // 팩의 카탈로그는 이진 쿠킹본이다
                    return DevCommandFailure::makeFormat( "mod.read %#: not found", listArgument[0] );
                string line{ StringUtil::trim( text ) };
                for ( utf8& ch : line )
                {
                    const bool bLineBreak = ch == '\r' || ch == '\n';
                    if ( bLineBreak || ch == '\t' )
                        ch = ' ';
                }
                // 둘째 인자는 글에 있어야 할 조각이다. 시나리오가 답 글을 찾지 않고 명령 결과로 판정한다.
                if ( listArgument.size() == 2 && line.find( listArgument[1] ) == string::npos )
                    return DevCommandFailure::makeFormat( "mod.read %#: no '%#' in the text", listArgument[0], listArgument[1] );
                if ( line.size() > kReplyLineLimit )
                    line.resize( kReplyLineLimit );
                return DevCommandReply::okFormat( "mod.read %#: %#", listArgument[0], line );
            }

            /** @brief `mod.pack <id>` — 소스 모드를 배포 형태로 묶어 내보내기 폴더에 둔다(`ModSession::exportPackedMod`). */
            static DevCommandResult runPack( const vector<string>& listArgument )
            {
                const GameConfig* const pGameConfig = GameInstanceSubsystem::findSubsystem<const GameConfig>();
                if ( pGameConfig == nullptr )
                    return DevCommandFailure::make( "mod.pack: no game config" );
                AbsolutePath folder;
                if ( ModSession::exportPackedMod( listArgument[0], pGameConfig->_packRoot.get(), folder ) == false )
                    return DevCommandFailure::makeFormat( "mod.pack %#: failed (see the error above)", listArgument[0] );
                return DevCommandReply::okFormat( "mod.pack %#: %#", listArgument[0], folder.str() );
            }

            [[nodiscard]] static bool readActiveCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const ModSession* const pSession = GameInstanceSubsystem::findSubsystem<ModSession>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->getDigest()._listEntry.size() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( ModStatus, "mod.status", "mod.status", "Show the mods of this session: count, id@version#content hash list and the config hash", &ModSessionDevCommandsInternal::runStatus );
    SW_DEV_COMMAND( ModRead, "mod.read", "mod.read <asset id> [<expected text>]", "Read a text asset through the asset entrance (mod packs included) and reply its text on one line; fail if it lacks the expected text",
                    &ModSessionDevCommandsInternal::runRead );
    SW_DEV_COMMAND( ModPack, "mod.pack", "mod.pack <mod id>", "Pack the source mod <id> from the Mods folder into ModPacks/<id> (mod.xml + content.pack) for a shipping package",
                    &ModSessionDevCommandsInternal::runPack );
    SW_AUTOMATION_WATCH( modActiveCount, "Mods.ActiveCount", "Mods mounted for this game session", &ModSessionDevCommandsInternal::readActiveCount, Simulation );
} // namespace sw
