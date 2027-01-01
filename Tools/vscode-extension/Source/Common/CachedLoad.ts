/** 처음 물을 때 읽고 `reset` 까지 붙드는 값. 실패는 붙들지 않고(다음에 다시 읽는다), 읽는 사이 `reset` 되면 다음 물음이 다시 읽는다. */
export class CachedLoad<T> {
    private loading: Promise<T> | null = null;

    constructor(private readonly load: () => Promise<T>) {}

    reset(): void {
        this.loading = null;
    }

    get(): Promise<T> {
        if (this.loading !== null) return this.loading;
        const loading = this.load();
        this.loading = loading;
        loading.catch(() => {
            if (this.loading === loading) this.loading = null;
        });
        return loading;
    }
}

/**
 * 문서 판마다 한 번만 계산한다. 전구는 커서가 움직일 때마다 조건을 보는데, 그때마다 clangd 에 문서 심볼을 물으면
 * 글을 고치지 않고 움직이기만 해도 요청이 쌓인다. 실패한 계산은 남기지 않는다(다음에 다시 묻는다).
 */
export class VersionCache<T> {
    private readonly entries = new Map<string, { version: number; value: Promise<T> }>();

    get(key: string, version: number, compute: () => Promise<T>): Promise<T> {
        const found = this.entries.get(key);
        if (found?.version === version) return found.value;
        const entry = { version, value: compute() };
        this.entries.set(key, entry);
        entry.value.catch(() => {
            if (this.entries.get(key) === entry) this.entries.delete(key);
        });
        return entry.value;
    }

    delete(key: string): void {
        this.entries.delete(key);
    }
}
