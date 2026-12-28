#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileSession.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"

namespace sw
{
    ShaderCompileSession::ShaderCompileSession( const AssetPaths& assetPaths )
        : _pResolver{}
        , _mutex{}
        , _inputMap{}
        , _shadowedHeadersMap{}
        , _inputHashMap{}
    {
        optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( assetPaths, sw::make_shared<ShaderIncludeCache>() );
        if ( resolver.has_value() )
            _pResolver = sw::make_shared<const ShaderSourceResolver>( std::move( *resolver ) );
    }

    shared_ptr<const expected<ShaderCompileInput>> ShaderCompileSession::resolve( const ShaderSourceID& source )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _inputMap.find( source.str() );
            if ( iter != _inputMap.end() )
                return iter->second;
        }
        // 디스크는 잠금 밖에서 본다 — 두 워커가 같은 소스를 함께 풀어도 답이 같다.
        shared_ptr<const expected<ShaderCompileInput>> pInput = sw::make_shared<expected<ShaderCompileInput>>( _pResolver->resolve( source ) );
        ScopedLock<mutex>                              lock{ _mutex };
        return _inputMap.emplace( source.str(), std::move( pInput ) ).first->second;
    }

    bool ShaderCompileSession::validateNoShadowedHeaders( const DiskPath& shadersFolder, vector<string>& outProblems )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _shadowedHeadersMap.find( shadersFolder.str() );
            if ( iter != _shadowedHeadersMap.end() )
            {
                outProblems = iter->second._problems;
                return iter->second._bClean;
            }
        }
        ShadowedHeaders headers;
        headers._bClean = _pResolver->getIncludeResolver().validateNoShadowedHeaders( shadersFolder, headers._problems );
        outProblems     = headers._problems;
        ScopedLock<mutex> lock{ _mutex };
        return _shadowedHeadersMap.emplace( shadersFolder.str(), std::move( headers ) ).first->second._bClean;
    }

    bool ShaderCompileSession::isRecordFresh( const CookRecord& record, const CookJobDesc& desc ) const
    {
        return isEveryInputFresh( record._inputs ) && record.isKeyCurrent( desc );
    }

    bool ShaderCompileSession::isEveryInputFresh( const vector<CookInput>& inputs ) const
    {
        const CookInput* const pChanged = VectorUtil::findIf( inputs, [this]( const CookInput& input )
        { return input.isChangedFrom( computeInputHash( input ) ); } );
        return pChanged == nullptr;
    }

    expected<optional<uint64>> ShaderCompileSession::computeInputHash( const CookInput& input ) const
    {
        string key = input.makeSourceKey();
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        iter = _inputHashMap.find( key );
            if ( iter != _inputHashMap.end() )
                return iter->second;
        }
        expected<optional<uint64>> hash = input.computeCurrentHash();
        if ( hash.has_value() == false )
            return hash; // 읽기 실패는 남기지 않는다 — 다음 물음이 다시 읽는다
        ScopedLock<mutex> lock{ _mutex };
        return _inputHashMap.emplace( std::move( key ), *hash ).first->second;
    }
} // namespace sw
