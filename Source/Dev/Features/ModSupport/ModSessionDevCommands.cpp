/**
 * @file ModSessionDevCommands.cpp
 * @brief `ModSession` 의 개발 명령 · 자동화 감시 값입니다. 개발 기능 DLL 이라 배포 구성은 짓지 않는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/AssetPackIndex.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/PackStorageSettings.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/ContentHash.h"
#include "Engine/Content/Pack/PackManager.h"
#include "Engine/Content/Pack/PackReader.h"
#include "Engine/Serialization/Compose/AssetComposition.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModPackBuilder.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModResolver.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSession.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ModSessionDevCommandsInternal
        {
            static constexpr size_t kReplyLineLimit = 200; ///< `mod.read` 답의 글자 수 상한

            static DevCommandResult runStatus( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                const ModSession* const pSession = game::findSubsystem<ModSession>();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "mods: no mod session" );
                const ModSetDigest&                      digest = pSession->getDigest();
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "mods: %# active [%#] config %#", digest._listEntry.size(), digest.toText(), digest._configHash );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            static DevCommandResult runRead( const vector<string>& listArgument )
            {
                if ( listArgument.empty() || listArgument.size() > 2 )
                    return DevCommandFailure::invalidArguments();
                string text;
                if ( XMLReadUtil::readText( AssetID{ listArgument[0] }, text ) == false ) // 팩의 카탈로그는 이진 쿠킹본이다
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "mod.read %#: not found", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                string line{ StringUtil::trim( text ) };
                for ( utf8& ch : line )
                {
                    const bool bLineBreak = ch == '\r' || ch == '\n';
                    if ( bLineBreak || ch == '\t' )
                        ch = ' ';
                }
                // 둘째 인자는 글에 있어야 할 조각이다. 시나리오가 답 글을 찾지 않고 명령 결과로 판정한다.
                if ( listArgument.size() == 2 && line.find( listArgument[1] ) == string::npos )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "mod.read %#: no '%#' in the text", listArgument[0], listArgument[1] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                if ( line.size() > kReplyLineLimit )
                    line.resize( kReplyLineLimit );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "mod.read %#: %#", listArgument[0], line );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            /** @brief `mod.pack <id>` — 소스 모드를 배포 형태로 묶어 내보내기 폴더에 둔다(`ModSession::exportPackedMod`). */
            static DevCommandResult runPack( const vector<string>& listArgument )
            {
                const GameConfig* const pGameConfig = game::findSubsystem<const GameConfig>();
                if ( listArgument.size() != 1 || pGameConfig == nullptr )
                    return DevCommandFailure::invalidArguments();
                AbsolutePath folder;
                if ( ModSession::exportPackedMod( listArgument[0], pGameConfig->_packRoot.get(), folder ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "mod.pack %#: failed (see the error above)", listArgument[0] );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "mod.pack %#: %#", listArgument[0], folder.str() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }

            [[nodiscard]] static bool readActiveCount( const GameObjectManager* pManager, float64& outValue )
            {
                (void)pManager;
                const ModSession* const pSession = game::findSubsystem<ModSession>();
                if ( pSession == nullptr )
                    return false;
                outValue = static_cast<float64>( pSession->getDigest()._listEntry.size() );
                return true;
            }
        };
    } // namespace

    SW_DEV_COMMAND( ModStatus, "mod.status", "mod.status", "Show the mods of this session: count, id@version#content hash list and the config hash", &ModSessionDevCommandsInternal::runStatus );
    SW_DEV_COMMAND( ModRead, "mod.read", "mod.read <asset id> [expected text]", "Read a text asset through the asset entrance (mod packs included) and reply its text on one line; fail if it lacks the expected text",
                    &ModSessionDevCommandsInternal::runRead );
    SW_DEV_COMMAND( ModPack, "mod.pack", "mod.pack <mod id>", "Pack the source mod <id> from the Mods folder into Saved/ModPacks/<id> (mod.xml + content.pack) for a shipping package",
                    &ModSessionDevCommandsInternal::runPack );
    SW_AUTOMATION_WATCH( modActiveCount, "Mods.ActiveCount", "Mods mounted for this game session", &ModSessionDevCommandsInternal::readActiveCount, Simulation );
} // namespace sw
