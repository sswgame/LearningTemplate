#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompileClaims.h"

namespace sw
{
    ShaderCompileClaims::ScopedShaderCompileClaim::ScopedShaderCompileClaim( ShaderCompileClaims& claims, uint64 textKey )
        : _claims{ claims }
        , _textKey{ textKey }
    {
        _claims.acquire( _textKey );
    }

    ShaderCompileClaims::ScopedShaderCompileClaim::~ScopedShaderCompileClaim()
    {
        _claims.release( _textKey );
    }

    ShaderCompileClaims::ShaderCompileClaims()
        : _mutex{}
        , _cvReleased{}
        , _uniqueTextKey{}
    {
    }

    void ShaderCompileClaims::acquire( uint64 textKey )
    {
        unique_lock<mutex> lock{ _mutex };
        while ( _uniqueTextKey.insert( textKey ).second == false )
        {
            _cvReleased.wait( lock );
        }
    }

    void ShaderCompileClaims::release( uint64 textKey )
    {
        {
            scoped_lock<mutex> lock{ _mutex };
            _uniqueTextKey.erase( textKey );
        }
        _cvReleased.notify_all();
    }
} // namespace sw
