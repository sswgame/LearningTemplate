#include "pch.h"

#include "Engine/Data/Content/CookCodeDigest.h"

#include "CookCodeDigest.gen.h"

namespace
{
    /** @brief @p cooker 의 코드 지문을 찾는 입력 목록의 키입니다. 지문을 나눠 쓰는 작업만 이름과 다르다. */
    const utf8* findDigestKey( const sw::CookerID cooker )
    {
        switch ( cooker )
        {
            case sw::CookerID::PackDependency:
            case sw::CookerID::PackGameRules:
                return sw::CookCodeDigest::getName( sw::CookerID::Pack );
            case sw::CookerID::Shader:
                return "ShaderCompiler";
            default:
                return sw::CookCodeDigest::getName( cooker );
        }
    }
} // namespace

namespace sw
{
    const utf8* CookCodeDigest::getName( const CookerID cooker )
    {
#define SW_COOKER_ID_NAME( Name ) #Name,
        static constexpr const utf8* kArrName[] = { SW_COOKER_ID_TABLE( SW_COOKER_ID_NAME ) };
#undef SW_COOKER_ID_NAME
        static_assert( SW_COUNT_OF( kArrName ) == static_cast<size_t>( CookerID::Count ), "열거자와 이름은 SW_COOKER_ID_TABLE 한 표에서 나온다" );
        const size_t index = static_cast<size_t>( cooker );
        return index < SW_COUNT_OF( kArrName ) ? kArrName[index] : "";
    }

    uint64 CookCodeDigest::find( const CookerID cooker )
    {
        const string_view key = findDigestKey( cooker );
        for ( const CookCodeDigestRow& row : cookcode::kArrRow )
        {
            if ( key == row._pName )
                return row._digest;
        }
        return 0;
    }

    const utf8* CookCodeDigest::getShaderCompilerVersion()
    {
        return cookcode::kShaderCompilerVersion;
    }
} // namespace sw
