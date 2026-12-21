#include "pch.h"

#include "Engine/Renderer/Frame/Resource/PathTextureSet.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Serialization/Reference/DataPath.h"

namespace sw
{
    PathTextureSet::PathTextureSet()
        : _listEntry{}
    {
    }

    PathTextureSet::~PathTextureSet() = default;

    void PathTextureSet::request( const hashed_string& path )
    {
        if ( engine::isEveryEngineSubsystemBound() == false )
            return;
        (void)getOrCreateEntry( path );
    }

    const Texture2D* PathTextureSet::requestReady( const DataPath& path, const utf8* pKind )
    {
        if ( path.isSet() == false || engine::isEveryEngineSubsystemBound() == false )
            return nullptr;
        // 이미 청한 경로는 글로 찾는다 — 해시 · 이름 표 잠금(`hashed_string` 만들기)은 처음 보는 경로에서만 치른다.
        Entry* pEntry = nullptr;
        for ( Entry& entry : _listEntry )
        {
            if ( hashed_string::isSameNameText( entry._path.view(), path.get() ) )
            {
                entry._bUsed = SW_TRUE;
                pEntry       = &entry;
                break;
            }
        }
        if ( pEntry == nullptr )
            pEntry = &getOrCreateEntry( hashed_string( path.get().c_str() ) );
        Entry& entry = *pEntry;
        if ( entry._load.hasFailed() && entry._bFailureReported == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "PathTextureSet.LoadFailed", "%# '%#' could not be loaded (%#) - it is left out", pKind, entry._path.c_str(), entry._load.getError().c_str() );
            entry._bFailureReported = SW_TRUE;
        }
        return entry._load.isReady() ? entry._load.getOperation()->getTexture() : nullptr;
    }

    const Texture2D* PathTextureSet::findReady( const DataPath& path ) const
    {
        for ( const Entry& entry : _listEntry )
        {
            if ( hashed_string::isSameNameText( entry._path.view(), path.get() ) )
                return entry._load.isReady() ? entry._load.getOperation()->getTexture() : nullptr;
        }
        return nullptr;
    }

    const Texture2D* PathTextureSet::findReady( const hashed_string& path ) const
    {
        const Entry* pEntry = findEntry( path );
        return pEntry != nullptr && pEntry->_load.isReady() ? pEntry->_load.getOperation()->getTexture() : nullptr;
    }

    RHITextureSRVIndex PathTextureSet::findReadySRV( const hashed_string& path ) const
    {
        const Texture2D* pTexture = findReady( path );
        return pTexture != nullptr && pTexture->isRHIValid() ? pTexture->getSRV() : kInvalidDescriptorIndex;
    }

    bool PathTextureSet::isPending( const hashed_string& path ) const
    {
        const Entry* pEntry = findEntry( path );
        return pEntry != nullptr && pEntry->_load.isValid() && pEntry->_load.isReady() == false && pEntry->_load.hasFailed() == false;
    }

    void PathTextureSet::pruneUnused()
    {
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._bUsed == SW_FALSE; } );
        for ( Entry& entry : _listEntry )
        {
            entry._bUsed = SW_FALSE;
        }
    }

    void PathTextureSet::release()
    {
        _listEntry.clear();
    }

    PathTextureSet::Entry& PathTextureSet::getOrCreateEntry( const hashed_string& path )
    {
        for ( Entry& entry : _listEntry )
        {
            if ( entry._path == path )
            {
                entry._bUsed = SW_TRUE;
                return entry;
            }
        }
        // 렌더 스레드가 디스크를 기다리지 않게 워커가 읽는다 — 다 읽기 전 프레임은 그 텍스처를 쓰는 그리기를 뺀다.
        Entry& added = _listEntry.emplace_back();
        added._path  = path;
        added._load  = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>().request( path.view(), ExecutionPlacement::Worker, TextureStreamingGroup::NeverStream );
        added._bUsed = SW_TRUE;
        return added;
    }

    const PathTextureSet::Entry* PathTextureSet::findEntry( const hashed_string& path ) const
    {
        return VectorUtil::findBy<&Entry::_path>( _listEntry, path );
    }
} // namespace sw
