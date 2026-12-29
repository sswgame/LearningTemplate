/**
 * @file DeferredLibraryUnloadQueue.h
 * @brief 핫 리로드로 교체된 옛 모듈 라이브러리를 바로 언로드하지 않고, 최근 몇 번의 연쇄 리로드(배치)만큼 남겨 두는 큐입니다.
 *
 * @note 핫 리로드(`ModuleHotReloadManager`)만 쓰고, Shipping 빌드에서 함께 빠집니다(`Source/Host/GameHost/CMakeLists.txt` 의 제외 목록).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 교체된 옛 라이브러리를 배치 단위로 남겨 두었다가, 배치가 상한을 넘으면 가장 오래된 배치부터 언로드합니다.
     * @details 옛 코드를 가리키는 것(델리게이트, 함수 포인터, vtable, 문자열 리터럴)이 어딘가 남아 있어도, 라이브러리가 로드돼 있는 동안은
     *          크래시가 나지 않고 옛 동작이 한 번 더 돈다. 배치 안에서는 나중에 넣은 것(의존하는 쪽)부터 언로드합니다.
     */
    REFLECT( DevReflect )
    class DeferredLibraryUnloadQueue final
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @param maxBatchCount 남겨 둘 배치 수입니다. 이보다 오래된 배치는 언로드합니다. 0 이면 넣자마자 언로드합니다. */
        explicit DeferredLibraryUnloadQueue( uint32 maxBatchCount );

        /** @brief 새 연쇄 리로드를 시작합니다. 이 뒤에 넣는 라이브러리는 새 배치에 듭니다. */
        void beginBatch();
        /**
         * @brief 교체된 옛 라이브러리 @p library 를 넘겨받아 지금 배치에 넣고, 배치가 상한을 넘으면 가장 오래된 배치를 언로드합니다. 빈 값이면 아무것도 하지 않습니다.
         * @param shadowPath 라이브러리의 섀도 복사본 경로입니다. 언로드할 때 지웁니다.
         */
        void deferUnload( string_view moduleName, DynamicLibrary library, const AbsolutePath& shadowPath );
        /** @brief 남은 배치를 오래된 것부터 모두 언로드합니다. 살아 있는 모듈을 언로드하기 전에 부릅니다. */
        void unloadAll();

    private:
        /**
         * @brief 가장 오래된 배치 하나를 언로드합니다. 배치 안에서는 나중에 넣은 것(의존하는 쪽)부터 언로드합니다.
         * @details 언로드를 미룬 라이브러리는 같은 배치의 미룬 라이브러리나 지금 살아 있는 라이브러리에만 바인딩돼 있다(의존이 바뀌면 의존하는
         *          모듈도 같은 연쇄로 바뀐다). 그래서 오래된 배치부터 언로드해도 아직 쓰이는 라이브러리를 먼저 언로드하는 일이 없다.
         */
        FUNCTION( TestCallable )
        void unloadOldestBatch();

    public:
        /** @brief 교체되어 내려갈 차례를 기다리는 옛 라이브러리입니다. */
        struct DeferredLibrary
        {
            string         _moduleName;
            AbsolutePath   _shadowPath;
            DynamicLibrary _library{};
            uint32         _batchID{ 0 };
        };

    private:
        PROPERTY( NoSave )
        vector<DeferredLibrary> _listLibrary;   ///< 언로드를 미룬 옛 라이브러리. 오래된 것부터
        uint32                  _batchID;       ///< 연쇄 리로드마다 오르는 배치 번호
        uint32                  _maxBatchCount; ///< 남겨 둘 배치 수
    };
} // namespace sw
