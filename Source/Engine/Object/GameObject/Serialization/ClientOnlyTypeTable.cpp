#include "pch.h"

#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/BuildConfig.h"
#include "Core/Log/Logger.h"

#include "Engine/Config/EngineDefaultSettings.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Serialization/Compose/AssetTags.h"
#include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        struct ClientOnlyTypeTableInternal
        {
            /** @brief 이 프로세스가 전용 서버로 섰으면 true 입니다. 서버 구성은 언제나, 개발 구성(Game)은 `Engine::initialize` 가 정한 역할(`target` 축 — 에디터가 띄운 Server)로 가린다. */
            static bool isServerHost()
            {
                if constexpr ( build::kWithClientCode == false )
                    return true;
                else
                    return engine::isEveryEngineSubsystemBound() && engine::getSubsystem<AssetTags>().capture().contains( "target.server" );
            }

            /** @brief 표가 쓰이는 프로세스입니다 — 서버 코드를 지은 구성이 전용 서버로 섰을 때다. */
            static bool isTableNeeded() { return build::kWithServerCode && isServerHost(); }

            /** @brief 표를 읽어 이름 집합을 만듭니다(기동이 한 번 부른다). 없거나 틀리면 오류를 남기고 nullptr 이라 서버 기동이 멈춘다. */
            static shared_ptr<const unordered_set<string>> load()
            {
                shared_ptr<unordered_set<string>> pSetName = make_shared<unordered_set<string>>();
                const AbsolutePath                path     = ProcessRoots::get()._binary.join( ClientOnlyTypeTable::kTableFile );
                JSONDocument                      document;
                if ( document.loadFromFile( path ) == false )
                {
                    SW_LOG_ERROR_ID( "ClientOnlyTypeTable.TableUnreadable", "Client-only type table %# could not be read - the dedicated server does not start", path.str() );
                    return nullptr;
                }
                const JSONValue listType = document.getRoot().get( "listType" );
                if ( listType.isArray() == false )
                {
                    SW_LOG_ERROR_ID( "ClientOnlyTypeTable.TableInvalid", "Client-only type table %# needs listType", path.str() );
                    return nullptr;
                }
                for ( size_t index = 0; index < listType.size(); ++index )
                {
                    pSetName->insert( listType.at( index ).asString() );
                }
                return pSetName;
            }
        };

        using ClientOnlyTypeNames = EngineStartupSettings<unordered_set<string>, &ClientOnlyTypeTableInternal::load, &ClientOnlyTypeTableInternal::isTableNeeded>;
    } // namespace

    bool ClientOnlyTypeTable::isClientOnlyTypeSkipped( const string_view typeName )
    {
        if constexpr ( build::kWithServerCode == false )
        {
            (void)typeName;
            return false; // 클라이언트는 그 형식을 지었다 — 모르면 진짜 모르는 형식이다
        }
        else
        {
            if ( ClientOnlyTypeTableInternal::isServerHost() == false )
                return false; // 클라이언트 호스트는 그 모듈을 올렸다 — 모르면 진짜 모르는 형식이다
            const unordered_set<string>& setName = ClientOnlyTypeNames::get();
            return setName.find( string( typeName ) ) != setName.end();
        }
    }
} // namespace sw
