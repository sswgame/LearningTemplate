#include "pch.h"

#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

namespace sw
{
    AssetIOPolicy::AssetIOPolicy()
        : _mutex{}
        , _inheritanceMaxDepth{}
        , _pIdentityRules{}
    {
    }

    AssetIOPolicy::~AssetIOPolicy() = default;

    void AssetIOPolicy::setInheritanceMaxDepth( uint32 maxDepth )
    {
        scoped_lock<mutex> lock{ _mutex };
        _inheritanceMaxDepth = maxDepth;
    }

    optional<uint32> AssetIOPolicy::findInheritanceMaxDepth() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _inheritanceMaxDepth;
    }

    void AssetIOPolicy::setIdentityRules( const AssetIdentityRules& rules )
    {
        shared_ptr<const AssetIdentityRules> pRules = make_shared<AssetIdentityRules>( rules );
        scoped_lock<mutex>                   lock{ _mutex };
        _pIdentityRules = std::move( pRules );
    }

    bool AssetIOPolicy::writeAssetText( const AbsolutePath& absPath, string_view text ) const
    {
        shared_ptr<const AssetIdentityRules> pRules;
        {
            scoped_lock<mutex> lock{ _mutex };
            pRules = _pIdentityRules;
        }
        if ( pRules == nullptr )
        {
            SW_LOG_ERROR_ID( "AssetIOPolicy.NoIdentityRules", "'%#' 를 저장하지 않습니다 - 에셋 정체성 규칙이 없습니다(소스 트리에서 뜬 엔진의 기동 뒤에만 저장한다)", absPath.str() );
            return false;
        }
        return pRules->writeAssetText( absPath, text ); // 잠금 밖이다 - 디스크 쓰기와 에셋 색인을 지난다
    }
} // namespace sw
