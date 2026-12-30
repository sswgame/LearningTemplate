#include "pch.h"

#include "Dev/Engine/Data/Content/ScopedLocalContentHashCache.h"

#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/ContentHash.h"

namespace sw
{
    namespace
    {
        /** @brief 로컬 캐시 파일(`<프로젝트>/build/Cache/ContentHashCacheSubsystem.bin`)을 싣습니다. 못 읽으면 경고합니다. */
        void loadLocalCache()
        {
            const expected<void> loaded = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().load( ProcessRoots::get()._cache.join( "ContentHashCacheSubsystem.bin" ) );
            if ( loaded.has_value() == false )
                SW_LOG_WARNING_ID( "ContentHashCacheSubsystem.LocalCacheDropped", "Content hash cache dropped - every file is hashed again: %#", loaded.error() );
        }
    } // namespace

    ScopedLocalContentHashCache::ScopedLocalContentHashCache( LocalContentHashCacheUse use )
        : _use{ use }
    {
        loadLocalCache();
    }

    ScopedLocalContentHashCache::~ScopedLocalContentHashCache()
    {
        if ( _use != LocalContentHashCacheUse::LoadAndSave )
            return;
        loadLocalCache();
        const expected<void> saved = engine::EngineScopeUtil::getSubsystem<ContentHashCacheSubsystem>().save();
        if ( saved.has_value() == false )
            SW_LOG_WARNING_ID( "ContentHashCacheSubsystem.LocalCacheNotSaved", "Content hash cache not saved - the next run hashes every file again: %#", saved.error() );
    }
} // namespace sw
