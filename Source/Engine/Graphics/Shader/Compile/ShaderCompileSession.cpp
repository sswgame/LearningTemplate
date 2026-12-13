#include "pch.h"

#include "Engine/Graphics/Shader/Compile/ShaderCompileSession.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Asset/Cook/CookRecord.h"
#include "Engine/Content/CookJob.h"

namespace sw
{
    ShaderCompileSession::ShaderCompileSession( const AssetPaths& assetPaths )
        : _pResolver{}
        , _mutex{}
        , _mapInput{}
        , _mapShadowedHeaders{}
        , _mapInputHash{}
    {
        optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( assetPaths, sw::make_shared<ShaderIncludeCache>() );
        if ( resolver.has_value() )
            _pResolver = sw::make_shared<const ShaderSourceResolver>( std::move( *resolver ) );
    }

    shared_ptr<const expected<ShaderCompileInput>> ShaderCompileSession::resolve( const ShaderSourceID& source )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _mapInput.find( source.str() );
            if ( iter != _mapInput.end() )
                return iter->second;
        }
        // 디스크는 잠금 밖에서 본다 — 두 워커가 같은 소스를 함께 풀어도 답이 같다.
        shared_ptr<const expected<ShaderCompileInput>> pInput = sw::make_shared<expected<ShaderCompileInput>>( _pResolver->resolve( source ) );
        ScopedLock<mutex>                              lock{ _mutex };
        return _mapInput.emplace( source.str(), std::move( pInput ) ).first->second;
    }

    bool ShaderCompileSession::findShadowedHeaders( const DiskPath& shadersFolder, vector<string>& outListProblem )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _mapShadowedHeaders.find( shadersFolder.str() );
            if ( iter != _mapShadowedHeaders.end() )
            {
                outListProblem = iter->second._listProblem;
                return iter->second._bClean;
            }
        }
        ShadowedHeaders headers;
        headers._bClean = _pResolver->getIncludeResolver().findShadowedHeaders( shadersFolder, headers._listProblem );
        outListProblem  = headers._listProblem;
        ScopedLock<mutex> lock{ _mutex };
        return _mapShadowedHeaders.emplace( shadersFolder.str(), std::move( headers ) ).first->second._bClean;
    }

    bool ShaderCompileSession::isRecordFresh( const CookRecord& record, const CookJobDesc& desc )
    {
        return isEveryInputFresh( record._listInput ) && CookJob::computeKey( desc, record._listInput ) == record._key;
    }

    bool ShaderCompileSession::isEveryInputFresh( const vector<CookInput>& listInput )
    {
        const CookInput* const pChanged = VectorUtil::findIf( listInput, [this]( const CookInput& input )
        {
            const expected<optional<uint64>> hash = computeInputHash( input );
            return hash.has_value() == false || *hash != input._contentHash; // 읽지 못한 입력은 바뀐 것이다
        } );
        return pChanged == nullptr;
    }

    expected<optional<uint64>> ShaderCompileSession::computeInputHash( const CookInput& input )
    {
        string key = input.makeSourceKey();
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _mapInputHash.find( key );
            if ( iter != _mapInputHash.end() )
                return iter->second;
        }
        const expected<optional<uint64>> hash = input.computeCurrentHash();
        if ( hash.has_value() == false )
            return hash; // 읽기 실패는 남기지 않는다 — 다음 물음이 다시 읽는다
        ScopedLock<mutex> lock{ _mutex };
        return _mapInputHash.emplace( std::move( key ), *hash ).first->second;
    }
} // namespace sw
