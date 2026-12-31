#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileSession.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"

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
            scoped_lock<mutex> lock{ _mutex };
            const auto         iter = _mapInput.find( source.str() );
            if ( iter != _mapInput.end() )
                return iter->second;
        }
        // 디스크는 잠금 밖에서 본다 — 두 워커가 같은 소스를 함께 풀어도 답이 같다.
        shared_ptr<const expected<ShaderCompileInput>> pInput = sw::make_shared<expected<ShaderCompileInput>>( _pResolver->resolve( source ) );
        if ( pInput->has_value() == false )
            return pInput; // 실패는 남기지 않는다 — 다른 프로세스(그래프 굽기)가 곧 쓸 소스일 수 있고, 세션은 바깥 쓰기를 모른다
        scoped_lock<mutex> lock{ _mutex };
        return _mapInput.emplace( source.str(), std::move( pInput ) ).first->second;
    }

    bool ShaderCompileSession::validateNoShadowedHeaders( const DiskPath& shadersFolder, vector<string>& outListProblem )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         iter = _mapShadowedHeaders.find( shadersFolder.str() );
            if ( iter != _mapShadowedHeaders.end() )
            {
                outListProblem = iter->second._listProblem;
                return iter->second._bClean;
            }
        }
        ShadowedHeaders headers;
        headers._bClean = _pResolver->getIncludeResolver().validateNoShadowedHeaders( shadersFolder, headers._listProblem );
        outListProblem  = headers._listProblem;
        scoped_lock<mutex> lock{ _mutex };
        return _mapShadowedHeaders.emplace( shadersFolder.str(), std::move( headers ) ).first->second._bClean;
    }

    bool ShaderCompileSession::isRecordFresh( const CookRecord& record, const CookJobDesc& desc ) const
    {
        return isEveryInputFresh( record._listInput ) && record.isKeyCurrent( desc );
    }

    bool ShaderCompileSession::isEveryInputFresh( const vector<CookInput>& listInput ) const
    {
        struct MissingInput
        {
            const CookInput*           _pInput{ nullptr };
            string                     _key;
            expected<optional<uint64>> _hash;
        };
        vector<MissingInput> listMissing;
        {
            scoped_lock<mutex> lock{ _mutex };
            for ( const CookInput& input : listInput )
            {
                string     key  = input.makeSourceKey();
                const auto iter = _mapInputHash.find( key );
                if ( iter == _mapInputHash.end() )
                    listMissing.push_back( MissingInput{ &input, std::move( key ), optional<uint64>{} } );
                else if ( input.isChangedFrom( iter->second ) )
                    return false;
            }
        }
        if ( listMissing.empty() )
            return true;

        // 새 세션의 첫 물음은 입력 수십 개의 도장을 디스크에서 본다 — 프레임 안에서 묻는 쪽이 있어 작업 풀과 나눈다.
        EngineThreadAccess::parallelFor( span<MissingInput>( listMissing ), ParallelSchedule::byCost(), []( uint32, MissingInput& missing )
        { missing._hash = missing._pInput->computeCurrentHash(); } );

        bool               bFresh = true;
        scoped_lock<mutex> lock{ _mutex };
        for ( MissingInput& missing : listMissing )
        {
            if ( missing._pInput->isChangedFrom( missing._hash ) )
                bFresh = false;
            if ( missing._hash.has_value() ) // 읽기 실패는 남기지 않는다 — 다음 물음이 다시 읽는다
                _mapInputHash.emplace( std::move( missing._key ), *missing._hash );
        }
        return bFresh;
    }
} // namespace sw
