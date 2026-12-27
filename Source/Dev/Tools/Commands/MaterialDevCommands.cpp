#include "pch.h"

#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialParameterCollection.h"
#include "Engine/Rendering/Graphics/Material/MaterialTagIndex.h"

namespace sw
{
    namespace
    {
        /** @brief 머티리얼 값을 런타임에 바꾸고(`matswitch` · `matparam`) 읽지 않은 머티리얼을 태그로 찾는(`matfind`) 개발 명령입니다. */
        struct MaterialDevCommandsInternal
        {
            static constexpr size_t kMaxListedMaterial = 16; ///< `matfind` 답에 적는 머티리얼 수 상한(수는 모두 센다)

            /**
             * @brief `matfind <keyword|shader> <값> [머티리얼]` — 키워드(define 이름)를 켠 머티리얼이나 그 셰이더로 그리는 머티리얼을 찾습니다(`MaterialTagIndex`). 읽지 않은 머티리얼도 든다.
             * @details 유니티 에디터의 "이 셰이더 키워드를 쓰는 머티리얼 찾기", 언리얼 에셋 레지스트리 태그 질의 자리다. 쿠킹본은 팩의 색인을, 소스는 머티리얼을 읽어 같은 줄을 만든다.
             *          셋째 인자(에셋 id)를 주면 그 머티리얼이 결과에 없을 때 진다 — 시나리오가 색인을 확인한다.
             */
            static DevCommandResult runFind( const vector<string>& listArgument )
            {
                const bool bKeyword = listArgument[0] == "keyword";
                const bool bShader  = listArgument[0] == "shader";
                if ( bKeyword == false && bShader == false )
                    return DevCommandFailure::invalidArguments();
                vector<string> listDomain;
                if ( ContentPackManifest::collectContentPackRoots( listDomain ) == false )
                    return DevCommandFailure::make( "the content domains could not be listed" );
                const expected<MaterialTagIndex> index = MaterialTagIndex::loadMounted( listDomain );
                if ( index.has_value() == false )
                    return DevCommandFailure::makeFormat( "material index: %#", index.error() );
                // 기대 머티리얼(셋째 인자)은 에셋 인자다 — 결과의 경로와 견주려고 지금 경로로 푼다.
                const expected<string, DevCommandFailure> expectedPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument.size() == 3 ? string_view{ listArgument[2] } : string_view{} );
                if ( expectedPath.has_value() == false )
                    return DevCommandFailure::make( expectedPath.error() );
                const vector<string> listFound = bKeyword ? index->findByKeyword( listArgument[1] ) : index->findByShaderPath( listArgument[1] );
                DevCommandReply      reply     = DevCommandReply::ok();
                reply.appendFormat( "%# materials", listFound.size() );
                bool bExpectedFound = listArgument.size() == 2;
                for ( size_t foundIndex = 0; foundIndex < listFound.size(); ++foundIndex )
                {
                    // GUID 참조는 지금 경로로 적는다(색인에 없으면 참조 글 그대로).
                    const optional<AssetGUID> guid = AssetIndex::parseReferenceText( listFound[foundIndex] );
                    const optional<string>    path = guid.and_then( AssetIndex::resolve );
                    const string_view         name = path.has_value() ? string_view{ *path } : string_view{ listFound[foundIndex] };
                    bExpectedFound                 = bExpectedFound || name == *expectedPath;
                    if ( foundIndex < kMaxListedMaterial )
                        reply.appendFormat( " %#", name );
                }
                if ( bExpectedFound == false )
                    reply.appendFormat( " - %# is not among them", *expectedPath );
                return DevCommandReply::okOrFailure( bExpectedFound, reply.toString() );
            }

            /** @brief `matswitch <머티리얼> <스위치> <0|1>` — 캐시에 든 머티리얼의 런타임 스위치를 바꿉니다. 시나리오가 런타임 퍼뮤테이션 전환(물체가 사라지지 않는다)을 확인할 때 쓴다. */
            static DevCommandResult runSetStaticSwitch( const vector<string>& listArgument )
            {
                bool bOn = false;
                if ( StringUtil::tryParseBool( listArgument[2], bOn ) == false )
                    return DevCommandFailure::invalidArguments();
                const expected<string, DevCommandFailure> readMaterialPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( readMaterialPath.has_value() == false )
                    return DevCommandFailure::make( readMaterialPath.error() );
                const string&        materialPath = *readMaterialPath;
                MaterialCache* const pCache       = AssetManager::findAssetCache<MaterialCache>( engine::findSubsystem<AssetManager>() );
                if ( pCache == nullptr || pCache->isCached( materialPath ) == false )
                    return DevCommandFailure::makeFormat( "material %# is not loaded", materialPath );
                Material* const pMaterial = pCache->acquire( materialPath );
                const bool      bSet      = pMaterial != nullptr && pMaterial->setStaticSwitch( hashed_string( string_view( listArgument[1] ) ), bOn );
                pCache->release( materialPath );
                if ( bSet == false )
                    return DevCommandFailure::makeFormat( "could not set %# of %#", listArgument[1], materialPath );
                return DevCommandReply::okFormat( "set %#", listArgument[1] );
            }

            /** @brief `matparam <경로> <이름> <x> [y] [z] [w]` — 묶음의 값을 바꿉니다. 시나리오가 런타임 변경을 확인할 때 쓴다. */
            static DevCommandResult runSetValue( const vector<string>& listArgument )
            {
                float4 value{};
                for ( size_t index = 2; index < listArgument.size(); ++index )
                {
                    float32 component{ 0.0f };
                    if ( StringUtil::parseFloat( listArgument[index], component ) == false )
                        return DevCommandFailure::makeFormat( "not a number: %#", listArgument[index] );
                    ( index == 2 ? value._x : index == 3 ? value._y
                                          : index == 4   ? value._z
                                                         : value._w ) = component;
                }
                const expected<string, DevCommandFailure> collectionPath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
                if ( collectionPath.has_value() == false )
                    return DevCommandFailure::make( collectionPath.error() );
                const shared_ptr<MaterialParameterCollection> pCollection = MaterialParameterCollection::acquire( AssetID{ *collectionPath } );
                if ( pCollection == nullptr || pCollection->setValue( hashed_string( string_view( listArgument[1] ) ), value ) == false )
                    return DevCommandFailure::makeFormat( "could not set %# of %#", listArgument[1], *collectionPath );
                return DevCommandReply::okFormat( "set %#", listArgument[1] );
            }
        };
    } // namespace

    SW_DEV_COMMAND( MaterialStaticSwitch, "matswitch", "matswitch <material> <switch> <0|1>", "Turn a runtime static switch (bShaderFeature=\"0\") of a loaded material on or off",
                    &MaterialDevCommandsInternal::runSetStaticSwitch );
    SW_DEV_COMMAND( MaterialFind, "matfind", "matfind <keyword|shader> <value> [material]", "List the materials whose asset state turns a keyword on or that draw with a shader (loaded or not)",
                    &MaterialDevCommandsInternal::runFind );
    SW_DEV_COMMAND( MaterialParameter, "matparam", "matparam <collection> <name> <x> [y] [z] [w]", "Set a value of a material parameter collection; every material bound to it follows",
                    &MaterialDevCommandsInternal::runSetValue );
} // namespace sw
