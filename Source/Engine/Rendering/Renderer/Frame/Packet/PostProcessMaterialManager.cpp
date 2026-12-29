#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/View/RenderViewSettings.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderPacketViewSetup.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    RenderPacketViewSetup::PostProcessMaterialManager::PostProcessMaterialManager()
        : _listEntry{}
        , _frame{ 1 }
    {
    }

    RenderPacketViewSetup::PostProcessMaterialManager::~PostProcessMaterialManager()
    {
        releaseAll();
    }

    RenderPacketViewSetup::PostProcessMaterialManager::Entry* RenderPacketViewSetup::PostProcessMaterialManager::getOrCreateEntry( const hashed_string& path )
    {
        Entry* pFound = VectorUtil::findBy<&Entry::_path>( _listEntry, path );
        if ( pFound != nullptr )
            return pFound;
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return nullptr;
        MaterialCache& cache     = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
        Material*      pMaterial = cache.acquire( path.view() );
        if ( pMaterial == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "PostProcessMaterialManager.CouldNotAcquire", "Post process material '%#' could not be acquired - the blendable is not drawn", path.c_str() );
            return nullptr;
        }
        cache.requestInitialize( path.view() );
        _listEntry.push_back( Entry{ path, pMaterial, _frame, SW_FALSE } );
        return &_listEntry.back();
    }

    void RenderPacketViewSetup::PostProcessMaterialManager::resolve( RenderViewSettings& inoutSettings )
    {
        inoutSettings._listPostProcessMaterial.clear();
        // 뷰마다 프레임마다 불린다 — 블렌더블이 없으면 입력 캡처를 하지 않는다
        if ( inoutSettings._postProcess._listBlendable.empty() )
            return;
        const MaterialRenderInputs inputs = MaterialRenderInputs::capture(); // 사본을 맞출 머티리얼 밖 입력 — 이번 해석의 모든 머티리얼이 같은 값을 본다
        for ( const PostProcessBlendable& blendable : inoutSettings._postProcess._listBlendable )
        {
            if ( blendable.isActive() == false )
                continue;
            Entry* pEntry = getOrCreateEntry( blendable._materialPath.getKey() );
            if ( pEntry == nullptr )
                continue;
            pEntry->_lastUsedFrame = _frame;
            Material& material     = *pEntry->_pMaterial;
            // 읽는 중이면 이번 프레임은 싣지 않는다(다음 프레임에 실린다). 실패는 머티리얼이 이유를 남겼다.
            if ( material.getInitState() != AsyncLoadState::Ready )
                continue;
            if ( material.getPermutations().hasAlwaysDefine( kMaterialDomainPostProcessDefine ) == false )
            {
                if ( pEntry->_bDomainReported == SW_FALSE )
                {
                    SW_LOG_ERROR_ID( "PostProcessMaterialManager.NotPostProcessDomain", "Blendable material '%#' is not a PostProcess domain material (no %# in _alwaysDefines) - it is not drawn", pEntry->_path.c_str(),
                                     kMaterialDomainPostProcessDefine );
                }
                pEntry->_bDomainReported = SW_TRUE;
                continue;
            }
            RenderViewSettings::PostProcessMaterialDraw draw;
            draw._binding      = material.updateRenderBinding( inputs );
            draw._shaderPath   = material.getShaderPath();
            draw._materialPath = pEntry->_path;
            draw._weight       = blendable._weight;
            draw._location     = blendable._location;
            if ( draw._binding.isValid() == false || draw._binding._data->_bytes.empty() )
                continue; // 레이아웃 오류 — 머티리얼이 이유를 남겼다
            inoutSettings._listPostProcessMaterial.push_back( std::move( draw ) );
        }
    }

    void RenderPacketViewSetup::PostProcessMaterialManager::endFrame()
    {
        // 이번 프레임에 어느 뷰도 쓰지 않은 머티리얼은 놓는다 — 볼륨을 나간 뒤에도 참조를 쥐면 머티리얼이 캐시에 남는다.
        const uint64 frame = _frame;
        for ( Entry& entry : _listEntry )
        {
            if ( entry._lastUsedFrame == frame || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
                continue;
            engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>().release( entry._path.view() );
            entry._pMaterial = nullptr;
        }
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._pMaterial == nullptr; } );
        ++_frame;
    }

    void RenderPacketViewSetup::PostProcessMaterialManager::releaseAll()
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
        {
            MaterialCache& cache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<MaterialCache>();
            for ( const Entry& entry : _listEntry )
            {
                cache.release( entry._path.view() );
            }
        }
        _listEntry.clear();
    }
} // namespace sw
