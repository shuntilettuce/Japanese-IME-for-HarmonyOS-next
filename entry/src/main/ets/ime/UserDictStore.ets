import dataPreferences from '@ohos.data.preferences';
import type common from '@ohos.app.ability.common';

// Reading→word dictionary persisted via @ohos.data.preferences, shared between
// the main app (registration UI) and the IME extension (conversion).
// The store name is parameterised so the same API backs both the public user
// dictionary ('shunti_userdict') and the hidden developer dictionary
// ('shunti_globaldict'). key 'v1' = JSON of Record<よみ, 単語[]>.
//
// Pack (パック) names live in the same preferences file under key 'packs_v1'
// as JSON of Record<"よみ\t単語", パック名>. Keeping them in a separate key
// keeps the original Record<よみ, 単語[]> format intact so older versions load
// the words and simply ignore the pack metadata; missing packs read as ''.
export interface UserDictWordPair {
  reading: string;
  surface: string;
}

export interface UserDictData {
  words: Record<string, string[]>;
  packs: Record<string, string>;
}

export class UserDictStore {
  private static readonly STORE: string = 'shunti_userdict';
  private static readonly KEY: string = 'v1';
  private static readonly PACKS_KEY: string = 'packs_v1';

  static packKey(yomi: string, word: string): string {
    return yomi + '\t' + word;
  }

  private static parseWords(raw: string): Record<string, string[]> {
    const clean: Record<string, string[]> = {};
    let parsed: Record<string, string[]> = {};
    try {
      parsed = JSON.parse(raw) as Record<string, string[]>;
    } catch (_e) {
      return clean;
    }
    if (parsed === null || typeof parsed !== 'object') { return clean; }
    for (const k of Object.keys(parsed)) {
      // Only keep well-shaped entries (a non-empty array of strings) so a
      // corrupt on-disk value can never reach the converter as a surprise
      // type -- see ConjugationEngine.buildUserExpansion's guards.
      const v = parsed[k];
      if (Array.isArray(v) && v.length > 0) {
        const words = v.filter((w: string) => typeof w === 'string' && w.length > 0);
        if (words.length > 0) { clean[k] = words; }
      }
    }
    return clean;
  }

  private static parsePacks(raw: string): Record<string, string> {
    const clean: Record<string, string> = {};
    let parsed: Record<string, string> = {};
    try {
      parsed = JSON.parse(raw) as Record<string, string>;
    } catch (_e) {
      return clean;
    }
    if (parsed === null || typeof parsed !== 'object') { return clean; }
    for (const k of Object.keys(parsed)) {
      const v = parsed[k];
      if (typeof v === 'string' && v.length > 0) { clean[k] = v; }
    }
    return clean;
  }

  private static prunePacks(
    packs: Record<string, string>,
    words: Record<string, string[]>
  ): Record<string, string> {
    const out: Record<string, string> = {};
    for (const k of Object.keys(packs)) {
      const p = packs[k];
      if (typeof p !== 'string' || p.length === 0) { continue; }
      const tab = k.indexOf('\t');
      if (tab <= 0) { continue; }
      const yomi = k.slice(0, tab);
      const word = k.slice(tab + 1);
      const list = words[yomi];
      if (Array.isArray(list) && list.indexOf(word) >= 0) { out[k] = p; }
    }
    return out;
  }

  // Load words and packs fresh from disk. forceReload drops the in-process
  // cache so writes made by the other process (app ⇄ IME) are picked up.
  static async loadWithPacks(
    context: common.Context,
    forceReload: boolean = false,
    storeName: string = UserDictStore.STORE
  ): Promise<UserDictData> {
    try {
      if (forceReload) {
        await dataPreferences.removePreferencesFromCache(context, storeName);
      }
      const prefs = await dataPreferences.getPreferences(context, storeName);
      const raw = await prefs.get(UserDictStore.KEY, '{}');
      const rawPacks = await prefs.get(UserDictStore.PACKS_KEY, '{}');
      const words = UserDictStore.parseWords(String(raw));
      const packs = UserDictStore.prunePacks(UserDictStore.parsePacks(String(rawPacks)), words);
      return { words: words, packs: packs };
    } catch (_e) {
      return { words: {}, packs: {} };
    }
  }

  // Load a dictionary fresh from disk. forceReload drops the in-process cache so
  // writes made by the other process (app ⇄ IME) are picked up.
  static async load(
    context: common.Context,
    forceReload: boolean = false,
    storeName: string = UserDictStore.STORE
  ): Promise<Record<string, string[]>> {
    const data = await UserDictStore.loadWithPacks(context, forceReload, storeName);
    return data.words;
  }

  static async saveWithPacks(
    context: common.Context,
    data: UserDictData,
    storeName: string = UserDictStore.STORE
  ): Promise<void> {
    try {
      const prefs = await dataPreferences.getPreferences(context, storeName);
      const packs = UserDictStore.prunePacks(data.packs, data.words);
      await prefs.put(UserDictStore.KEY, JSON.stringify(data.words));
      await prefs.put(UserDictStore.PACKS_KEY, JSON.stringify(packs));
      await prefs.flush();
    } catch (_e) {}
  }

  static async save(
    context: common.Context,
    dict: Record<string, string[]>,
    storeName: string = UserDictStore.STORE
  ): Promise<void> {
    try {
      const prefs = await dataPreferences.getPreferences(context, storeName);
      const rawPacks = await prefs.get(UserDictStore.PACKS_KEY, '{}');
      const packs = UserDictStore.prunePacks(UserDictStore.parsePacks(String(rawPacks)), dict);
      await prefs.put(UserDictStore.KEY, JSON.stringify(dict));
      await prefs.put(UserDictStore.PACKS_KEY, JSON.stringify(packs));
      await prefs.flush();
    } catch (_e) {}
  }

  // Add missing reading→word pairs (名詞) to the named pack, skipping pairs
  // that already exist in any pack. Returns how many words were added.
  static async addMissing(
    context: common.Context,
    items: UserDictWordPair[],
    pack: string,
    storeName: string = UserDictStore.STORE
  ): Promise<number> {
    if (items.length === 0) { return 0; }
    const data = await UserDictStore.loadWithPacks(context, true, storeName);
    let added = 0;
    for (const it of items) {
      const yomi = it.reading.trim();
      const word = it.surface.trim();
      if (yomi.length === 0 || word.length === 0) { continue; }
      const list = data.words[yomi];
      if (Array.isArray(list) && list.indexOf(word) >= 0) { continue; }
      const nextList: string[] = [word];
      if (Array.isArray(list)) {
        for (const w of list) { nextList.push(w); }
      }
      data.words[yomi] = nextList;
      if (pack.length > 0) {
        data.packs[UserDictStore.packKey(yomi, word)] = pack;
      }
      added++;
    }
    if (added > 0) { await UserDictStore.saveWithPacks(context, data, storeName); }
    return added;
  }

  // Add a reading→word pair. Returns the updated dictionary.
  static add(
    dict: Record<string, string[]>,
    yomi: string,
    word: string
  ): Record<string, string[]> {
    if (yomi.length === 0 || word.length === 0) { return dict; }
    const list = dict[yomi] ?? [];
    if (!list.includes(word)) {
      // New words go first so they lead the candidate list.
      dict[yomi] = [word, ...list];
    }
    return dict;
  }

  // Remove a specific reading→word pair. Returns the updated dictionary.
  static remove(
    dict: Record<string, string[]>,
    yomi: string,
    word: string
  ): Record<string, string[]> {
    const list = dict[yomi];
    if (!list) { return dict; }
    const next = list.filter((w: string) => w !== word);
    dict[yomi] = next;
    return dict;
  }
}
