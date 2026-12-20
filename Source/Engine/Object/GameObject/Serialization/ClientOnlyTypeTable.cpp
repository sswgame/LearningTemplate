#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Container/unordered_set.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultSettings.h"
#include "Engine/Object/GameObject/Serialization/ObjectStateSerializer.h"
#include "Engine/Serialization/Compose/AssetTags.h"

#include "ClientOnlyTypeNames.gen.h"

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

            /** @brief 빌드가 이미지에 구운 표(`ClientOnlyTypeNames.gen.h`)로 이름 집합을 만듭니다(기동이 한 번 부른다). */
            static shared_ptr<const unordered_set<string>> load()
            {
                shared_ptr<unordered_set<string>> pSetName = make_shared<unordered_set<string>>();
                for ( const char* const* ppName = clientonly::kArrTypeName; *ppName != nullptr; ++ppName )
                {
                    pSetName->insert( string( *ppName ) );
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
            return ContainerUtil::contains( setName, typeName );
        }
    }
} // namespace sw
