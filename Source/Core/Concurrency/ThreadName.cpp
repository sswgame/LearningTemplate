#include "pch.h"

#include "Core/Concurrency/ThreadName.h"

#include "Core/Base/Constants.h"

#include <cstring>

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
    #include <pthread.h>
#elif defined( SW_PLATFORM_WEB )
    #include <emscripten/threading.h>
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        constexpr uint8 kUTF8LeadMask         = 0xC0u;
        constexpr uint8 kUTF8ContinuationBits = 0x80u; ///< 이어지는 바이트(10xxxxxx)

        /**
         * @brief @p pName 을 @p maxBytes 바이트 안에서 UTF-8 글자 경계로 잘라 @p pOut(`maxBytes + 1` 칸)에 담습니다. 두 플랫폼이 같은 규칙으로 자른다.
         * @details Concurrency(층 1)는 String(층 4)의 `StringUtil::floorToUTF8Boundary` 를 보지 못해 같은 규칙(`Macros.cpp` 의 `markTruncated`)을 여기 둔다.
         */
        [[maybe_unused]] void copyTruncatedAtCharacter( const utf8* pName, utf8* pOut, size_t maxBytes ) // 웹은 이름을 그대로 넘겨 쓰지 않는다
        {
            size_t length = 0;
            while ( length < maxBytes && pName[length] != '\0' )
            {
                ++length;
            }
            // 잘렸으면 `pName[length]` 가 잘려 나가는 첫 바이트다. 이어지는 바이트(10xxxxxx)면 글자가 반 토막 나므로 그 글자 앞까지 물린다.
            while ( length > 0 && ( static_cast<uint8>( pName[length] ) & kUTF8LeadMask ) == kUTF8ContinuationBits )
            {
                --length;
            }
            std::memcpy( pOut, pName, length );
            pOut[length] = '\0';
        }
    } // namespace

    void ThreadName::setCurrentThreadName( const utf8* pName )
    {
        if ( pName == nullptr || pName[0] == '\0' )
            return;

#if defined( SW_PLATFORM_WINDOWS )
        // SetThreadDescription 은 UTF-16 을 받는다. 63 바이트 안의 UTF-8 은 63 단위 안의 UTF-16 이라 넘치지 않는다(넘치면 변환이 실패해 이름이 아예 붙지 않았다).
        utf8 arrShort[constant::buffer::kMax64]{};
        copyTruncatedAtCharacter( pName, arrShort, constant::buffer::kMax64 - 1 );
        utf16       arrWide[constant::buffer::kMax64]{};
        const int32 written = MultiByteToWideChar( CP_UTF8, 0, arrShort, -1, arrWide, static_cast<int32>( constant::buffer::kMax64 ) );
        if ( written <= 0 )
            return;
        SetThreadDescription( GetCurrentThread(), arrWide );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        // comm 은 15 바이트까지다. 넘기면 pthread_setname_np 가 ERANGE 로 아무것도 하지 않으므로 잘라서 넘긴다.
        utf8 arrShort[kMaxPosixLength + 1]{};
        copyTruncatedAtCharacter( pName, arrShort, kMaxPosixLength );
        pthread_setname_np( pthread_self(), arrShort );
#elif defined( SW_PLATFORM_WEB )
        // 브라우저 개발자 도구의 워커 이름(웹에는 커널 스레드 이름이 없다).
        emscripten_set_thread_name( pthread_self(), pName );
#else
    #error "Unsupported platform"
#endif
    }

    bool ThreadName::tryGetCurrentThreadName( utf8* pOutName, uint32 capacity )
    {
        if ( pOutName == nullptr || capacity == 0 )
            return false;
        pOutName[0] = '\0';

#if defined( SW_PLATFORM_WINDOWS )
        PWSTR pWide = nullptr;
        if ( FAILED( GetThreadDescription( GetCurrentThread(), &pWide ) ) || pWide == nullptr )
            return false;
        const int32 written = WideCharToMultiByte( CP_UTF8, 0, pWide, -1, pOutName, static_cast<int32>( capacity ), nullptr, nullptr );
        LocalFree( pWide );
        if ( written <= 0 )
        {
            pOutName[0] = '\0';
            return false;
        }
        pOutName[capacity - 1] = '\0';
        return pOutName[0] != '\0';
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        utf8 arrShort[kMaxPosixLength + 1]{};
        if ( pthread_getname_np( pthread_self(), arrShort, sizeof( arrShort ) ) != 0 )
            return false;
        uint32 length = 0;
        while ( length + 1 < capacity && arrShort[length] != '\0' )
        {
            pOutName[length] = arrShort[length];
            ++length;
        }
        pOutName[length] = '\0';
        return length > 0;
#elif defined( SW_PLATFORM_POSIX )
        return false;
#else
    #error "Unsupported platform"
#endif
    }
} // namespace sw
