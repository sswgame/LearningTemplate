/**
 * @file ScopedGameFeature.h
 * @brief 켜진 게임 기능(`SW_GAME_FEATURE`) 묶음 하나가 게임 범위에 건 것(서비스 · 카탈로그 · 전역 변수 · 되돌릴 일)의 범위입니다 — 끄면(소멸하면) 건 역순으로 모두 거둡니다.
 * @details 범위는 둘 쓰인다. 게임 인스턴스가 gamesettings `gameFeatures` 로 `onInitialize` 뒤 · 첫 씬 전에 켜는 게임 범위 하나(인스턴스 내내), 미니게임(`MinigameSubsystem`)이
 *          정의의 `features` 로 들어갈 때 켜고 나올 때 끄는 것. 키트 23 개 이상이 한 게임 인스턴스에 등록되면 서비스 · 전역 값이 미니게임 사이로 새므로
 *          기능의 켜기 함수는 게임 범위가 아니라 이 범위만 받는다 — 거는 길이 모두 되돌릴 일을 함께 적어, 끄기를 빠뜨린 등록을 쓸 수 없다.
 *          언리얼 Game Features(`UGameFeatureAction::OnGameFeatureActivating` · `OnGameFeatureDeactivating`)와 같은 자리다(액션마다 끄기를 손으로 적지 않는 점만 다르다).
 *          서비스는 게임 범위(`GameInstanceSubsystem::findSubsystem<T>()`)에 그대로 걸린다 — 찾는 쪽은 기능 묶음을 몰라도 된다.
 *          카탈로그 선언: 기능이 읽는 종류는 켜기 함수(`registerCatalog`) 한 곳에만 적고, 팩 매니페스트에 그 종류의 줄이 있으면 선언된 것이다. 미니게임 범위는 제 이름이 소유인 줄을
 *          먼저 본다(`CatalogRule::OwnedData`), 게임 범위는 팩 공용 줄만 본다(`CatalogRule::PackData` — 게임 인스턴스의 필수 데이터와 같은 규칙).
 *          미니게임 정의에 종류 목록을 한 벌 더 적지 않는다 — 언리얼도 데이터 원천은 Game Feature 의 액션이 적고 Experience 정의가 되적지 않는다.
 *          해제 검사: 범위 밖으로 건 것(기능이 게임 범위 · 입력 맵 · 전역 변수를 직접 만진 것)은 되돌릴 일이 없으므로, 켜기 전 · 켠 뒤 · 끈 뒤의 사본을 견줘
 *          켜기가 바꾸고 끈 뒤에도 남은 칸 · 입력 레이어 · 전역 값을 오류로 알린다(시나리오 · 테스트의 로그 판정이 잡는다). 플레이 중 게임 · 시나리오가 바꾼 것은 기능의
 *          등록이 아니므로 보지 않는다. 언리얼은 기능을 내린 뒤 남은 것을 보지 않는다 — 형식이 막지 못하는 틈(직접 등록)을 여기서 잡는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <type_traits>

namespace sw
{
    class Component;
    class GlobalVariableManager;
    class InputMap;
    class SceneContentPreload;
    struct GamePack;

    /**
     * @class ScopedGameFeature
     * @brief 켜진 게임 기능 묶음 하나의 범위입니다. 만들면 빈 채로 켜진 상태이고, `activateFeatures` 가 기능을 겁니다. `deactivate`(또는 소멸)가 건 것을 역순으로 거둡니다.
     *        복사 · 이동은 막혀 있습니다(되돌릴 일이 이 주소를 쥔다).
     */
    class SW_GAME_API ScopedGameFeature
    {
    public:
        /** @brief 기능이 읽는 카탈로그(`registerCatalog`)의 파일을 팩 매니페스트의 어느 줄에서 찾는지입니다. */
        ENUM()
        enum class CatalogRule : uint8
        {
            OwnedData, ///< 범위 이름이 소유(`owner`)인 줄을 먼저, 없으면 팩 공용 줄(미니게임 범위 — `GamePack::makeOwnedDataPath`)
            PackData,  ///< 팩 공용 줄만(게임 범위 — gamesettings 데이터 항목, 빈 소유의 `GamePack::makeOwnedDataPath`)
        };

        /**
         * @param gameScope 서비스를 걸 게임 범위(이 범위보다 오래 산다)
         * @param variables 전역 변수 덮어쓰기의 매니저(이 범위보다 오래 산다)
         * @param packConfig 카탈로그 경로를 만드는 팩 설정(이 범위보다 오래 산다)
         * @param pInputMap 입력 레이어를 거는 입력 맵(이 범위보다 오래 산다). 입력 서비스가 없는 호스트(전용 서버 · 테스트)는 nullptr 이다
         * @param name 로그에 적는 범위 이름(미니게임 이름 · `gameFeatures`). `CatalogRule::OwnedData` 면 매니페스트 줄의 소유 이름이기도 하다
         * @param catalogRule 카탈로그 파일을 찾는 줄
         * @details 만들 때 해제 검사의 "켜기 전" 사본을 찍는다 — 기능 켜기보다 먼저 만든다.
         */
        ScopedGameFeature( SubsystemCollection& gameScope, GlobalVariableManager& variables, const GamePack& packConfig, InputMap* pInputMap, const hashed_string& name, CatalogRule catalogRule );
        /** @brief 아직 켜져 있으면 `deactivate` 합니다. */
        ~ScopedGameFeature();

        ScopedGameFeature( const ScopedGameFeature& )            = delete;
        ScopedGameFeature& operator=( const ScopedGameFeature& ) = delete;

        /** @brief 범위 이름입니다(로그용). */
        const hashed_string& getName() const { return _name; }

        /**
         * @brief 등록된 기능(`GameFeatureSubsystem`)을 @p listFeature 의 순서로 켭니다.
         * @return 겹친 이름 · 등록되지 않은 이름 · 켜기 함수가 진 기능이 있으면 알리고 false 입니다 — 그때까지 건 것은 범위에 남아 끌 때 거둔다(부르는 쪽이 범위를 버린다).
         */
        [[nodiscard]] bool activateFeatures( const vector<hashed_string>& listFeature );

        /**
         * @brief 카탈로그 @p TCatalog(종류 `TCatalog::kDataType`)를 공유 캐시에서 받아 게임 범위에 const 로 겁니다(`GameInstanceSubsystem::findSubsystem<const TCatalog>()`). 끌 때 풀고 놓습니다.
         * @details 팩 매니페스트에 그 종류의 줄이 있어야 한다(`CatalogRule`). 경로는 게임 인스턴스의 필수 데이터와 같은 규칙이다(`GamePack::makeOwnedDataPath`).
         *          공유 캐시의 `SharedAssetRef` 를 쥐고 다시 읽히면 `rebindReloadedCatalogs` 가 칸을 새 판으로 바꿔 건다 — 게임 인스턴스의 필수 카탈로그
         *          (`GameInstance::loadRequiredCatalog` · `followScopedSubsystem`)와 같은 길이다. 스냅숏 사본은 두지 않는다(찾는 쪽이 옛 판을 계속 보지 않게).
         * @return 경로를 못 만들거나(매니페스트에 줄이 없다) 못 읽거나 이미 걸려 있으면 알리고 false 입니다.
         */
        template <class TCatalog>
        [[nodiscard]] bool registerCatalog()
        {
            string path;
            if ( tryResolveCatalogPath( TCatalog::kDataType, path ) == false )
                return false;
            // 참조는 범위가 쥔 블록에 둔다 — 따라가기 일이 그 주소를 쥐고, 블록은 `deactivate` 가 따라가기를 지운 뒤에 놓는다.
            // 값은 공유 캐시가 쥐어 둔다 — 게임 인스턴스가 다시 서거나 미니게임에 다시 들어갈 때 파일이 그대로면 다시 읽지 않는다.
            shared_ptr<SharedAssetRef<TCatalog>> pRef     = make_shared<SharedAssetRef<TCatalog>>( SharedAssetCache<TCatalog>::loadRetained( path ) );
            const TCatalog* const                pCatalog = pRef->get();
            if ( pCatalog == nullptr )
            {
                reportCatalogFailure( TCatalog::kDataType, path );
                return false;
            }
            if ( registerService( pCatalog ) == false ) // const 칸이다 — 찾는 쪽은 `GameInstanceSubsystem::findSubsystem<const TCatalog>()`
                return false;
            // 끌 때의 풀기(위 `registerService` 의 되돌릴 일)는 타입으로 푼다 — 다시 건 판도 같은 칸이다
            const SharedAssetRef<TCatalog>* const pFollowed = pRef.get();
            _listHeldObject.push_back( pFollowed->snapshot() );
            _listFollow.push_back( SW_DELEGATE_LAMBDA( Delegate<void()>, [this, pFollowed]()
            {
                if ( _gameScope.rebindBorrowed( pFollowed->get() ) )
                    _listHeldObject.push_back( pFollowed->snapshot() ); // 밀려난 판도 쥔다 — 칸에서 찾은 날 포인터를 든 쪽이 끊기지 않게
            } ) );
            _listHeldObject.push_back( std::move( pRef ) ); // 놓기는 `deactivate` 끝이다
            _listCatalogPath.push_back( std::move( path ) );
            return true;
        }

        /**
         * @brief 다시 읽힌 카탈로그(`registerCatalog`)의 칸을 새 판으로 바꿔 걸고, 카탈로그가 가리키는 에셋의 미리 읽기를 한 프레임 진행합니다 — 게임 프레임 앞(틱 밖)에서 범위의 주인이 프레임마다 부른다. 끈 범위는 할 일이 없다.
         */
        void rebindReloadedCatalogs();

        /**
         * @brief 서비스 @p T 를 기본 생성해 이 범위가 쥐고 게임 범위에 겁니다(`GameInstanceSubsystem::findSubsystem<T>()`). 끌 때 풀고 지운다.
         * @details 게임 코드가 멤버로 쥐던 레지스트리(어빌리티 클래스 등)를 기능 수명으로 옮기는 자리다 — 언리얼 Game Feature 액션 `AddComponents` 가 켤 때 만들고 끌 때 지우는 것과 같다.
         * @return 같은 타입이 이미 걸려 있으면 알리고 false 입니다(`registerService`).
         */
        template <class T>
        [[nodiscard]] bool emplaceService()
        {
            shared_ptr<T> pService = make_shared<T>();
            if ( registerService( pService.get() ) == false )
                return false;
            _listHeldObject.push_back( std::move( pService ) ); // 풀기는 위에 적혔다 — 지우기는 `deactivate` 끝이다
            return true;
        }

        /**
         * @brief 받는 이름이 @p receiver 인 오브젝트(`GameFeatureReceiverComponent`)마다 @p TComponent 를 붙입니다 — 이미 시작한 것은 지금, 뒤에 시작하는 것은 그때. 끌 때 뗍니다.
         * @details 키트 하나를 켜면 카탈로그 · 서비스 · 컴포넌트가 한 번에 붙는 층이다 — 게임은 오브젝트에 받는 이름만 적고 키트의 컴포넌트를 프리팹마다 놓지 않는다
         *          (언리얼 Game Feature 액션 Add Components).
         * @return 게임 인스턴스가 없거나(`GameFeatureComponentSubsystem`) 받는 이름이 비었으면 알리고 false 입니다.
         */
        template <class TComponent>
        [[nodiscard]] bool addComponent( const utf8* pReceiver )
        {
            return addComponentRule( hashed_string( pReceiver ), TComponent::StaticType()->_name, nullptr );
        }
        /**
         * @brief 위와 같고, 붙인 직후 @p Configure 를 부릅니다 — 받는 쪽마다 같은 설정(어빌리티 세트 주기 등)을 키트가 형식 있는 함수 하나로 적는다(언리얼 Game Feature 액션 AddAbilities).
         * @details 설정 함수의 인자 형식이 @p TComponent 라 다른 컴포넌트로 부를 수 없다.
         */
        template <class TComponent, void ( *Configure )( TComponent& )>
        [[nodiscard]] bool addComponent( const utf8* pReceiver )
        {
            return addComponentRule( hashed_string( pReceiver ), TComponent::StaticType()->_name, []( Component& component )
            { Configure( static_cast<TComponent&>( component ) ); } );
        }

        /**
         * @brief 전역 변수 @p name 을 @p value 로 바꾸고, 끌 때 지금 값으로 되돌립니다.
         * @return 변수가 없거나 값을 받지 않으면 알리고 false 입니다(바꾸지 않는다).
         */
        [[nodiscard]] bool overrideGlobalVariable( string_view name, string_view value );

        /** @brief 끌 때 부를 일을 더합니다(입력 레이어 빼기 · 화면 닫기처럼 거는 길이 위에 없는 것). 건 역순으로 부른다. */
        void addCleanup( Delegate<void()> cleanup );
        /** @brief 구독을 범위가 들고, 끌 때 되돌릴 일과 같은 차례(건 역순)로 풉니다. */
        void holdSubscription( Subscription subscription );

        /** @brief 켜기가 끝났습니다 — 해제 검사의 "켠 뒤" 사본을 찍습니다. 부르지 않고 끄면(켜기 도중 실패) 끌 때 찍는다. */
        void finishActivation();

        /**
         * @brief 건 것을 역순으로 거두고 해제 검사를 합니다. 두 번 불러도 된다(검사는 한 번).
         * @return 끈 뒤에 남은 것(칸 · 입력 레이어 · 전역 값)의 수입니다. 0 이 아니면 하나씩 오류로 알렸다.
         */
        uint32 deactivate();

        /**
         * @brief 카탈로그만 거는 게임 기능의 켜기 함수입니다: `SW_GAME_FEATURE( Name, &ScopedGameFeature::activateCatalogFeature<ACatalog, BCatalog> )`. 적은 차례로 걸고 첫 실패에서 멈춘다.
         * @details 카탈로그를 하나 더 읽게 할 때 고칠 곳은 이 줄 하나다(미니게임 정의에는 적지 않는다).
         */
        template <class... TCatalog>
        [[nodiscard]] static bool activateCatalogFeature( ScopedGameFeature& scope )
        {
            return ( scope.registerCatalog<TCatalog>() && ... );
        }

    private:
        /** @brief `addComponent` 의 몸통입니다. */
        [[nodiscard]] bool addComponentRule( const hashed_string& receiver, const hashed_string& componentType, void ( *pConfigure )( Component& ) );
        /** @brief `registerCatalog` 의 경로입니다 — 경로를 못 만들면 알리고 false 입니다. */
        [[nodiscard]] bool tryResolveCatalogPath( const utf8* pType, string& outPath ) const;
        /** @brief 같은 타입이 이미 걸려 있음을 알립니다. */
        void reportServiceConflict( uint64 typeHash ) const;
        /** @brief 카탈로그를 읽지 못했음을 알립니다. */
        void reportCatalogFailure( const utf8* pType, const string& path ) const;

        /** @brief 범위 밖 상태의 한 시점 사본입니다 — 게임 범위의 칸 · 입력 레이어 스택 · 켜진 입력 레이어 · 전역 변수 이름 → 값(글). */
        struct StateSnapshot
        {
            vector<uint64>        _listServiceType{};
            vector<hashed_string> _listInputLayer{};
            vector<uint64>        _listInputLayerRequest{}; ///< `_listInputLayer` 와 같은 순서의 push 요청 id
            vector<hashed_string> _listEnabledInputLayer{}; ///< 스택 밖에서 켠 레이어도 빈 스택에서는 살아난다 — 켬도 따로 견준다
            map<string, string>   _mapGlobalValue{};        ///< 사이에 모듈이 변수를 더하거나 빼도 이름으로 맞춰 본다
        };
        /** @brief 지금 상태를 찍습니다. */
        StateSnapshot captureState() const;
        /** @brief 켜기가 바꾸고(`_before` ≠ `_activated`) 끈 뒤(@p after)에도 남은 것을 알리고 그 수를 돌려줍니다. */
        uint32 reportLeaks( const StateSnapshot& after ) const;

        /**
         * @brief @p pService 를 게임 범위에 타입 @p T 로 겁니다(`GameInstanceSubsystem::findSubsystem<T>()` 가 찾는다). 끌 때 풉니다. @p pService 는 끌 때까지 살아야 한다.
         * @return 같은 타입(const 든 아니든)이 게임 범위나 그 위(엔진)에 이미 있으면 알리고 false 입니다 — 기능 둘이 같은 서비스를 걸어 뒤의 것이 앞의 것을 소리 없이 가리지 않게.
         */
        template <class T>
        [[nodiscard]] bool registerService( T* pService )
        {
            using TPlain            = std::remove_const_t<T>;
            const bool bCanRegister = pService != nullptr && ISubsystemLocator::findSubsystemFrom<const TPlain>( &_gameScope ) == nullptr;
            if ( bCanRegister == false || _gameScope.registerBorrowed( pService ) == false )
            {
                reportServiceConflict( Hash::computeTypeKey<T>() );
                return false;
            }
            addCleanup( SW_DELEGATE_LAMBDA( Delegate<void()>, [this]()
            { _gameScope.unregisterBorrowed<T>(); } ) );
            return true;
        }

    private:
        SubsystemCollection&           _gameScope;       ///< 서비스를 거는 게임 범위
        GlobalVariableManager&         _variables;       ///< 전역 변수 덮어쓰기의 매니저
        const GamePack&                _gamePack;        ///< 카탈로그 경로의 팩 설정
        InputMap*                      _pInputMap;       ///< 입력 레이어를 거는 입력 맵(없으면 nullptr)
        hashed_string                  _name;            ///< 로그에 적는 범위 이름
        vector<Delegate<void()>>       _listCleanup;     ///< 끌 때 역순으로 부를 일
        vector<Delegate<void()>>       _listFollow;      ///< 다시 읽힌 카탈로그를 칸에 다시 거는 일(`registerCatalog`)
        vector<shared_ptr<const void>> _listHeldObject;  ///< 걸어 둔 카탈로그 · 쥔 서비스(끌 때 놓는다)
        vector<string>                 _listCatalogPath; ///< 건 카탈로그의 경로(`registerCatalog`) — 미리 읽기의 첫 목록이다
        /**
         * @brief 카탈로그가 가리키는 에셋(몬스터 모습 · 큐 프리팹)의 미리 읽기입니다. 그 이름으로 처음 스폰하는 프레임이 파일을 읽지 않는다. 끌 때 놓는다.
         * @details 캐시를 데울 뿐이라 스폰은 기다리지 않는다 — 다 읽기 전에 스폰하면 예전처럼 그 자리에서 읽는다(결과는 같다).
         */
        unique_ptr<SceneContentPreload> _pCatalogPreload;
        StateSnapshot                   _before;           ///< 켜기 전 사본(만들 때)
        StateSnapshot                   _activated;        ///< 켠 뒤 사본(`finishActivation`, 아니면 끌 때)
        CatalogRule                     _catalogRule;      ///< 카탈로그 파일을 찾는 줄
        uint8                           _bActivated   : 1; ///< `_activated` 를 찍었으면 1
        uint8                           _bDeactivated : 1; ///< 끄고 검사했으면 1
    };
} // namespace sw
