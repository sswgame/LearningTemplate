/**
 * @file ScopedContentSource.h
 * @brief 콘텐츠 정책(쿠킹본 · 소스)을 바꿨다가 소멸자에서 되돌리는 테스트 가드입니다(Tests 폴더라 배포에 없다).
 * @details 정책은 프로세스 전역 팩 매니저의 값이라 되돌리지 않으면 뒤 케이스가 바뀐 정책으로 돈다.
 */
#pragma once
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Content/Pack/PackManager.h"

namespace sw::test
{
    class ScopedContentSource
    {
    public:
        ScopedContentSource( PackManager& packs, ContentSource source )
            : _packs{ packs }
            , _previous{ packs.getContentSource() }
        {
            _packs.setContentSource( source );
        }
        ~ScopedContentSource() { _packs.setContentSource( _previous ); }

        ScopedContentSource( const ScopedContentSource& )            = delete;
        ScopedContentSource& operator=( const ScopedContentSource& ) = delete;

        /** @brief 가드가 살아 있는 동안 정책을 @p source 로 바꿉니다(되돌릴 값은 처음 것 그대로다). */
        void set( ContentSource source ) const { _packs.setContentSource( source ); }

    private:
        PackManager&        _packs;
        const ContentSource _previous;
    };
} // namespace sw::test
