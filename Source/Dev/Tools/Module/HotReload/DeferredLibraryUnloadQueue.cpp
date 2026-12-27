#include "pch.h"

#include "Dev/Tools/Module/HotReload/DeferredLibraryUnloadQueue.h"

#include "Core/Base/StdHeaders.h"
#include "Core/Module/DynamicLibrary.h"

#include "Dev/Tools/Module/HotReload/ModuleShadowCopy.h"

namespace sw
{
    DeferredLibraryUnloadQueue::DeferredLibraryUnloadQueue( uint32 maxBatchCount )
        : _libraries{}
        , _batchID{ 0 }
        , _maxBatchCount{ maxBatchCount }
    {
    }

    void DeferredLibraryUnloadQueue::beginBatch()
    {
        ++_batchID;
    }

    void DeferredLibraryUnloadQueue::deferUnload( string_view moduleName, DynamicLibrary library, const AbsolutePath& shadowPath )
    {
        if ( library.isValid() == false )
            return;

        DeferredLibrary deferredLibrary{};
        deferredLibrary._moduleName = string{ moduleName };
        deferredLibrary._shadowPath = shadowPath;
        deferredLibrary._library    = std::move( library );
        deferredLibrary._batchID    = _batchID;
        _libraries.push_back( std::move( deferredLibrary ) );

        // 목록은 배치 순서이고 배치 번호는 연쇄마다 하나씩 오른다. 가장 오래된 것이 마지막 N 번의 연쇄 밖이면 내린다.
        while ( _libraries.empty() == false && _libraries.back()._batchID - _libraries.front()._batchID >= _maxBatchCount )
        {
            unloadOldestBatch();
        }
    }

    void DeferredLibraryUnloadQueue::unloadOldestBatch()
    {
        if ( _libraries.empty() )
            return;

        const uint32 oldestBatchID = _libraries.front()._batchID;
        size_t       batchEnd{ 0 };
        while ( batchEnd < _libraries.size() && _libraries[batchEnd]._batchID == oldestBatchID )
        {
            ++batchEnd;
        }

        vector<AbsolutePath> shadowPaths; // 라이브러리를 모두 내린 뒤(매핑이 풀린 뒤) 한 번에 지운다
        for ( size_t libraryIndex = batchEnd; libraryIndex > 0; --libraryIndex )
        {
            DeferredLibrary& deferredLibrary = _libraries[libraryIndex - 1];
            SW_LOG_INFO_ID( "ModuleHotReloadManager.UnloadingDeferredModuleImage", "Unloading deferred module image %# (batch %#, handle=%#)", deferredLibrary._moduleName, deferredLibrary._batchID, deferredLibrary._library.getView().getOSHandle() );
            deferredLibrary._library.reset();
            shadowPaths.push_back( deferredLibrary._shadowPath );
        }
        ModuleShadowCopy::removeArtifacts( shadowPaths );
        _libraries.erase( _libraries.begin(), _libraries.begin() + static_cast<std::ptrdiff_t>( batchEnd ) );
    }

    void DeferredLibraryUnloadQueue::unloadAll()
    {
        while ( _libraries.empty() == false )
        {
            unloadOldestBatch();
        }
        // 다 내렸으면 목록의 용량도 돌려준다(`erase` 는 용량을 남긴다). 이 큐를 든 관리자는 엔진의 종료 누수 보고 뒤에 사라진다.
        _libraries = vector<DeferredLibrary>{};
    }
} // namespace sw
