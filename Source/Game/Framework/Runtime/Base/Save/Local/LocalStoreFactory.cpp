#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/LocalStoreFactory.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Base/Save/Local/FileLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStore.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/Local/ThreadedLocalStore.h"

namespace sw
{
    namespace
    {
        struct LocalStoreFactoryInternal
        {
            /** @brief 기반 백엔드 "file" 의 만들기 함수입니다. 디스크 자리만 연다. */
            static expected<unique_ptr<ILocalStoreBackend>> createFileStorage( const LocalStoreLocation& location, string_view gameName )
            {
                if ( location.getKind() == LocalStoreLocation::Kind::Memory )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the file local store backend needs a disk location (user data or absolute), not memory" } );
                return unique_ptr<ILocalStoreBackend>( sw::make_unique<FileLocalStoreBackend>( location.resolveDiskPath( gameName ) ) );
            }

            /** @brief 기반 백엔드 "memory" 의 만들기 함수입니다. 메모리 자리만 연다(디스크 자리를 주면 쓴 줄 알았던 세이브가 사라진다). */
            static expected<unique_ptr<ILocalStoreBackend>> createMemoryStorage( const LocalStoreLocation& location, string_view gameName )
            {
                (void)gameName;
                if ( location.getKind() != LocalStoreLocation::Kind::Memory )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the memory local store backend takes only a memory location" } );
                return unique_ptr<ILocalStoreBackend>( sw::make_unique<MemoryLocalStoreBackend>() );
            }
        };
    } // namespace

    SW_DEFINE_LOCKED_REGISTRATION_LIST( LocalStoreFactory::getEntries, const LocalStoreFactory, "LocalStoreFactory", RegistrationOrder::Insertion, true )

    // 기반 백엔드 둘 — 이 이미지(GameFramework)의 정적 등록이라 이미지를 내려도 남는다(만들기 함수가 이 이미지에 있다).
    static const LocalStoreFactoryRegistration s_fileBackendRegistration{ LocalStoreFactory::kFileBackendName, LocalStoreFactoryInternal::createFileStorage };
    static const LocalStoreFactoryRegistration s_memoryBackendRegistration{ LocalStoreFactory::kMemoryBackendName, LocalStoreFactoryInternal::createMemoryStorage };
} // namespace sw

namespace sw
{
    expected<unique_ptr<ILocalStore>> LocalStoreFactory::createLocalStore( string_view gameName, const LocalStoreDesc& settings, const LocalSealContext& sealContext )
    {
        const LocalStoreBackendCreateFunction createFunction = getEntries().withLock( [&settings]( const RegistrationList<const LocalStoreFactory>& list ) -> LocalStoreBackendCreateFunction
        {
            const LocalStoreFactory* const pBackend = list.findByName( settings._backend );
            return pBackend == nullptr ? nullptr : pBackend->_createFunction;
        } );
        if ( createFunction == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "the local store backend is not registered (file, memory, or a loaded kit's backend)", settings._backend } );
        expected<unique_ptr<ILocalStoreBackend>> storage = createFunction( settings._location, gameName );
        if ( storage.has_value() == false )
            return unexpected( storage.error() );
        return unique_ptr<ILocalStore>( sw::make_unique<ThreadedLocalStore>( std::move( *storage ), sealContext ) );
    }
} // namespace sw
