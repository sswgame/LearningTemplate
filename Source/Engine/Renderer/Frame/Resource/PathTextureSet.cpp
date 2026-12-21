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
        , _hashIndex{}
        , _bHashCollision{ SW_FALSE }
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
        const optional<size_t> index  = findIndexByText( path.get() );
        Entry*                 pEntry = nullptr;
        if ( index.has_value() )
        {
            pEntry         = &_listEntry[*index];
            pEntry->_bUsed = SW_TRUE;
        }
        else
        {
            pEntry = &getOrCreateEntry( hashed_string( path.get().c_str() ) );
        }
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
        const optional<size_t> index = findIndexByText( path.get() );
        return index.has_value() && _listEntry[*index]._load.isReady() ? _listEntry[*index]._load.getOperation()->getTexture() : nullptr;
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
        rebuildHashIndex();
    }

    void PathTextureSet::release()
    {
        _listEntry.clear();
        rebuildHashIndex();
    }

    void PathTextureSet::addToHashIndex( size_t index )
    {
        const hashed_string& path = _listEntry[index]._path;
        if ( _hashIndex.assign( path.view(), hashed_string::computeHash( path.view() ), static_cast<uint32>( index ) ).has_value() == false )
            _bHashCollision = SW_TRUE;
    }

    void PathTextureSet::rebuildHashIndex()
    {
        _hashIndex.clear();
        _bHashCollision = SW_FALSE;
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            addToHashIndex( index );
        }
    }

    optional<size_t> PathTextureSet::findIndexByText( string_view text ) const
    {
        const uint32* const pIndex = _hashIndex.find( hashed_string::computeHash( text ) );
        if ( pIndex != nullptr && hashed_string::isSameNameText( _listEntry[*pIndex]._path.view(), text ) )
            return static_cast<size_t>( *pIndex );
        if ( _bHashCollision == SW_FALSE )
            return nullopt;
        const Entry* pFound = VectorUtil::findIf( _listEntry, [text]( const Entry& entry )
        { return hashed_string::isSameNameText( entry._path.view(), text ); } );
        return pFound != nullptr ? optional<size_t>( static_cast<size_t>( pFound - _listEntry.data() ) ) : nullopt;
    }

    optional<size_t> PathTextureSet::findIndex( const hashed_string& path ) const
    {
        const uint32* const pIndex = _hashIndex.find( hashed_string::computeHash( path.view() ) );
        if ( pIndex != nullptr && _listEntry[*pIndex]._path == path )
            return static_cast<size_t>( *pIndex );
        if ( _bHashCollision == SW_FALSE )
            return nullopt;
        const Entry* pFound = VectorUtil::findBy<&Entry::_path>( _listEntry, path );
        return pFound != nullptr ? optional<size_t>( static_cast<size_t>( pFound - _listEntry.data() ) ) : nullopt;
    }

    PathTextureSet::Entry& PathTextureSet::getOrCreateEntry( const hashed_string& path )
    {
        const optional<size_t> found = findIndex( path );
        if ( found.has_value() )
        {
            Entry& entry = _listEntry[*found];
            entry._bUsed = SW_TRUE;
            return entry;
        }
        // 렌더 스레드가 디스크를 기다리지 않게 워커가 읽는다 — 다 읽기 전 프레임은 그 텍스처를 쓰는 그리기를 뺀다.
        Entry& added = _listEntry.emplace_back();
        added._path  = path;
        added._load  = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>().request( path.view(), ExecutionPlacement::Worker, TextureStreamingGroup::NeverStream );
        added._bUsed = SW_TRUE;
        addToHashIndex( _listEntry.size() - 1 );
        return added;
    }

    const PathTextureSet::Entry* PathTextureSet::findEntry( const hashed_string& path ) const
    {
        const optional<size_t> index = findIndex( path );
        return index.has_value() ? &_listEntry[*index] : nullptr;
    }
} // namespace sw
