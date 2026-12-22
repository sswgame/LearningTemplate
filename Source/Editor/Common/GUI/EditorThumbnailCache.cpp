#include "pch.h"

#include "Editor/Common/GUI/EditorThumbnailCache.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/LogOnce.h"

#include "Editor/Common/Backend/ImGuiRenderer.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

namespace sw::editor
{
    namespace
    {
        struct EditorThumbnailCacheInternal
        {
            /** @brief 읽기 · 올리기 경로의 텍스처 캐시입니다. 에디터가 프레임을 도는 동안은 늘 있다. */
            static TextureCache& requireTextureCache() { return editor::getSubsystem<AssetManager>().getAssetCache<TextureCache>(); }

            static ImGuiRenderer* findRenderer()
            {
                EditorRenderViewSubsystem* const pViews = editor::findSubsystem<EditorRenderViewSubsystem>();
                return pViews != nullptr ? pViews->getRenderer() : nullptr;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    EditorThumbnailCache::EditorThumbnailCache()
        : _mapEntry{}
        , _listPendingID{}
        , _listLoading{}
        , _listFailedID{}
        , _uniqueKnownID{}
        , _lookupKey{}
        , _textureGeneration{ 0 }
        , _frame{ 0 }
    {
    }

    EditorThumbnailCache::~EditorThumbnailCache()
    {
        clear();
    }

    void EditorThumbnailCache::releaseEntry( Entry& entry )
    {
        ImGuiRenderer* pBackend = EditorThumbnailCacheInternal::findRenderer();
        if ( entry._pTextureID != nullptr && pBackend != nullptr )
            pBackend->unregisterTexture( entry._pTextureID );
        entry._pTextureID    = nullptr;
        entry._pOperation    = nullptr; // 쥔 참조를 놓는다 — 마지막이면 엔진이 텍스처를 놓는다
        entry._textureHandle = nullptr;
    }

    void EditorThumbnailCache::clear()
    {
        for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); ++it )
        {
            releaseEntry( _mapEntry.valueAt( it ) );
        }
        _mapEntry.clear();
        _listPendingID.clear();
        _listLoading.clear(); // 핸들만 놓는다 — 워커가 읽던 로드는 엔진이 끝내고, 참조를 쥐었다면 로드 작업이 사라질 때 스스로 놓는다
        _listFailedID.clear();
        _uniqueKnownID.clear();
    }

    void EditorThumbnailCache::recordFailure( string assetID )
    {
        _listFailedID.push_back( std::move( assetID ) );
        while ( _listFailedID.size() > kMaxFailed )
        {
            _uniqueKnownID.erase( _listFailedID.front() ); // 잊힌 경로는 다시 보이면 새로 예약된다
            _listFailedID.pop_front();
        }
    }

    void* EditorThumbnailCache::findTexture( string_view assetID, float32* pOutAspect )
    {
        if ( assetID.empty() )
            return nullptr; // 경로를 정하지 않은 칸 — 읽기를 예약하지 않는다(부르는 쪽이 비었는지 먼저 묻지 않는다)
        // 보이는 칸마다 프레임마다 부른다 — 키를 새로 할당하지 않고 버퍼를 다시 쓴다. 새로 예약할 때만 사본을 만든다.
        PathText::normalizePathInto( assetID, _lookupKey );
        const string& key    = _lookupKey;
        Entry*        pEntry = _mapEntry.touch( key );
        if ( pEntry != nullptr )
        {
            pEntry->_lastUsedFrame = _frame;
            if ( pOutAspect != nullptr )
                *pOutAspect = pEntry->_aspect;
            return pEntry->_pTextureID;
        }
        // 예약 · 읽는 중 · 실패는 한 집합에 있다 — 프레임마다 보이는 모든 칸이 부르므로 목록을 훑지 않는다.
        if ( ContainerUtil::contains( _uniqueKnownID, key ) )
            return nullptr; // 예약 · 읽는 중 · 실패 — 대부분의 프레임
        _uniqueKnownID.insert( key );
        _listPendingID.push_back( key );
        return nullptr;
    }

    void EditorThumbnailCache::update()
    {
        ++_frame;
        if ( EditorThumbnailCacheInternal::findRenderer() == nullptr )
            return;

        // 다시 읽기 · 디바이스 교체로 텍스처가 바뀐 썸네일은 놓고 다음 그리기가 다시 예약한다. 캐시 세대가 같으면 바뀐 텍스처가 없으니 훑지 않는다.
        const TextureCache& textures   = EditorThumbnailCacheInternal::requireTextureCache();
        const uint64        generation = textures.getGeneration();
        if ( generation != _textureGeneration )
        {
            _textureGeneration = generation; // 훑는 동안 오른 세대는 다음 프레임이 다시 훑게 먼저 적는다
            for ( auto it = _mapEntry.begin(); it != _mapEntry.end(); )
            {
                const Texture2D* pTexture = textures.find( it->_key );
                const bool       bValid   = pTexture != nullptr && pTexture->isRHIValid() && pTexture->getHandle() == it->_value._textureHandle;
                if ( bValid )
                {
                    ++it;
                    continue;
                }
                releaseEntry( _mapEntry.valueAt( it ) );
                it = _mapEntry.erase( it );
            }
        }

        startLoads();
        finishLoads();
        evictOverCapacity();
    }

    void EditorThumbnailCache::startLoads()
    {
        if ( _listPendingID.empty() )
            return;
        TextureCache& textures = EditorThumbnailCacheInternal::requireTextureCache();
        while ( _listPendingID.empty() == false && _listLoading.size() < kMaxLoading )
        {
            const string assetID = std::move( _listPendingID.front() );
            _listPendingID.pop_front();

            // 디스크 읽기와 디코드는 워커에서 한다. 이미 올라가 있는 텍스처는 준비된 핸들이 바로 온다.
            const TextureHandle handle = textures.request( assetID, ExecutionPlacement::Worker, TextureStreamingGroup::NeverStream );
            if ( handle.isValid() == false )
            {
                recordFailure( assetID );
                continue;
            }
            _listLoading.push_back( Loading{ assetID, handle.getOperation() } );
        }
    }

    void EditorThumbnailCache::finishLoads()
    {
        for ( size_t loadingIndex = 0; loadingIndex < _listLoading.size(); )
        {
            const TextureLoadOperation& operation = *_listLoading[loadingIndex]._pOperation;
            // 올리기는 렌더 쪽 로드 펌프가 한다 — 여기서는 끝났는지만 본다.
            const AsyncLoadState state = operation.getState();
            if ( state == AsyncLoadState::Pending )
            {
                ++loadingIndex;
                continue;
            }
            const string assetID = _listLoading[loadingIndex]._assetID;
            if ( state == AsyncLoadState::Failed || applyReady( assetID, _listLoading[loadingIndex]._pOperation ) == false )
                recordFailure( assetID );
            else
                _uniqueKnownID.erase( assetID ); // 항목이 생겼다 — 이후엔 항목 목록이 답한다. 쫓겨나면 다시 예약할 수 있게 비운다
            // 로드 목록에서 지워도 항목이 로드 작업을 쥐었으므로(`applyReady`) 참조는 남는다.
            VectorUtil::removeAt( _listLoading, loadingIndex );
        }
    }

    bool EditorThumbnailCache::applyReady( const string& assetID, const shared_ptr<TextureLoadOperation>& pOperation )
    {
        const TextureCache& textures = EditorThumbnailCacheInternal::requireTextureCache();
        ImGuiRenderer*      pBackend = EditorThumbnailCacheInternal::findRenderer();
        // 끝난 로드가 참조를 쥐고 있다 — 다시 빌리지 않고(`acquire` 는 디바이스 스레드의 일) 그 로드 작업을 항목이 쥔다.
        const Texture2D* pTexture           = textures.find( assetID );
        const bool       bThumbnailUnusable = pTexture == nullptr || pTexture->isRHIValid() == false || pBackend == nullptr;
        if ( bThumbnailUnusable )
            return false;

        Entry entry{};
        entry._pOperation    = pOperation;
        entry._textureHandle = pTexture->getHandle();
        entry._pTextureID    = pBackend->registerTexture( entry._textureHandle, pTexture->getRenderTargetColorSpace() );
        entry._lastUsedFrame = _frame;
        entry._aspect        = static_cast<float32>( pTexture->getWidth() ) / static_cast<float32>( pTexture->getHeight() ); // 위에서 RHI 가 산 텍스처만 받았다 — 크기가 있다
        if ( entry._pTextureID == nullptr )
            return false;
        _mapEntry.insertOrAssign( assetID, std::move( entry ) );
        return true;
    }

    void EditorThumbnailCache::evictOverCapacity()
    {
        while ( _mapEntry.size() > kCapacity )
        {
            const auto itOldest = _mapEntry.begin();
            // 이번 프레임에 그린 것은 놓지 않는다 — 화면에 보이는 수가 용량보다 많으면 잠시 넘친다.
            if ( itOldest->_value._lastUsedFrame + 1 >= _frame )
                return;
            releaseEntry( _mapEntry.valueAt( itOldest ) );
            (void)_mapEntry.erase( itOldest );
        }
    }
} // namespace sw::editor
