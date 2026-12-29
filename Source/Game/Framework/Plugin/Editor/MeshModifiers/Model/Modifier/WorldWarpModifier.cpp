/**
 * @file WorldWarpModifier.cpp
 * @brief 월드 공간 워프 모디파이어를 구현합니다 — 공유 정의 파일의 스택을 워프 오브젝트의 공간에서 겁니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/WorldWarpModifier.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"

#include "Engine/Data/Content/AssetIO.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 워프 정의 에셋 @p assetID 를 @p outStack 으로 읽습니다(`AssetIO`). 못 읽거나 형식이 틀리면 false 입니다. */
        bool readWarpFile( string_view assetID, MeshModifierStack& outStack )
        {
            outStack.clear();
            string text;
            if ( AssetIO::readTextAsset( AssetID{ assetID }, text ) == false )
                return false;
            return outStack.readJSONText( text );
        }
    } // namespace

    WorldWarpModifier::WorldWarpModifier()
        : MeshModifier()
        , _warpStack{
    }
        , _loadedPath{}
        , _bLoadTried{ SW_FALSE }
        , _bLoaded{ SW_FALSE }
        , _fileParam{ addParam( MeshModifierParamDef{ "Warp File", MeshModifierParamType::AssetPath, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f }, 1, "Shared warp definition (modifier stack document)" }.withLayout( "Warp", "Warp definition file shared by every mesh bound to the same warp object" ).withAssetFilter( kFileExtension ) ) }
    {
        // 워프는 씬 오브젝트(공간 기준)의 자리에서 건다 — 메시 로컬로 시작하면 메시마다 다른 자리에서 휜다.
        setWorldSpace( true );
    }

    AssetWriteResult WorldWarpModifier::writeWarpFile( AssetWriter& writer, const MeshModifierStack& stack, const DiskPath& path )
    {
        const expected<string> text = stack.makeJSONText();
        if ( text.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WorldWarpModifier.NotWritable", "Warp file could not be written as JSON: %# - %# was not written", text.error(), path.str() );
            return AssetWriteResult::Failed;
        }
        return writer.writeText( path, *text );
    }

    void WorldWarpModifier::applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const
    {
        const string& path = getText( _fileParam );
        if ( path.empty() )
            return;
        const MeshModifierStack* pWarp = findWarp( path );
        if ( pWarp == nullptr || pWarp->getModifierCount() == 0 )
            return;
        // 하위 스택에게는 워프 공간(이 모디파이어의 공간 = 워프 오브젝트)이 메시 로컬이다 — `GroupModifier` 와 같다.
        const optional<MeshModifierEvaluation> subEvaluation = context.makeChildEvaluation();
        if ( subEvaluation.has_value() )
            pWarp->apply( inoutMesh, *subEvaluation );
    }

    const MeshModifierStack* WorldWarpModifier::getGPUChildStack() const
    {
        // 경로가 비었거나 못 읽은 워프는 CPU 도 항등이다 - 빈 스택으로 답해 GPU 가 "묶음인데 하위가 없다" 를 항등으로 잇는다
        static const MeshModifierStack kEmptyStack;
        const string&                  path  = getText( _fileParam );
        const MeshModifierStack*       pWarp = path.empty() ? nullptr : findWarp( path );
        return pWarp != nullptr ? pWarp : &kEmptyStack;
    }

    void WorldWarpModifier::onParamsChanged()
    {
        // 경로를 다시 고르면(같은 경로여도) 파일을 다시 읽는다 — 정의 파일을 고친 뒤 갱신하는 길이다.
        _bLoadTried = SW_FALSE;
    }

    const MeshModifierStack* WorldWarpModifier::findWarp( const string& path ) const
    {
        if ( _bLoadTried == false || _loadedPath != path )
        {
            _bLoadTried = SW_TRUE;
            _loadedPath = path;
            _bLoaded    = readWarpFile( path, _warpStack );
            if ( _bLoaded == false )
                SW_LOG_WARNING_ID( "WorldWarpModifier.WorldWarpFileCould", "World warp file '%#' could not be read or is malformed - skipped", path.c_str() );
        }
        return _bLoaded ? &_warpStack : nullptr;
    }

    SW_GAME_MESH_MODIFIER( WorldWarpModifier, "worldwarp", "World Warp", "Group", nullopt );
} // namespace sw::editor
