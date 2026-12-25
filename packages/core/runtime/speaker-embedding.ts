// On-device speaker embedding extraction from 16 kHz mono signed 16-bit PCM.
// On ESP32 builds that link the optional speaker-embedding component, runs
// log-Fbank preprocessing and quantized model inference from a named flash
// data partition on an external-RAM background task. Other targets report
// available() === false and return false/null without linking a model runtime.

export interface SpeakerEmbeddingResult {
  /** True when an embedding vector was computed; false on error. */
  ok: boolean;
  /** The float embedding vector, empty when !ok. */
  embedding: number[];
  /** Short diagnostic error code when !ok, empty string when ok. */
  error: string;
  /** Model load time in milliseconds (0 when already loaded). */
  loadMs: number;
  /** Feature extraction (Fbank + CMVN) time in milliseconds. */
  preprocessMs: number;
  /** Model inference time in milliseconds. */
  inferMs: number;
}

declare const __gea_SpeakerEmbedding: {
  available(): boolean;
  running(): boolean;
  start(partition: string, pcm: Uint8Array): boolean;
  poll(): number;
  embeddingLength(): number;
  embeddingAt(index: number): number;
  lastError(): string;
  lastLoadMs(): number;
  lastPreprocessMs(): number;
  lastInferMs(): number;
  unload(): void;
};

export class SpeakerEmbedding {
  /** True when the current target includes native speaker-embedding support. */
  static available(): boolean {
    return typeof __gea_SpeakerEmbedding !== 'undefined' && __gea_SpeakerEmbedding.available();
  }

  /** True while an embedding task is currently executing. */
  static running(): boolean {
    return typeof __gea_SpeakerEmbedding !== 'undefined' && __gea_SpeakerEmbedding.running();
  }

  /**
   * Copies 16 kHz mono signed 16-bit little-endian PCM bytes and starts
   * embedding extraction using the quantized model stored in `partition`.
   * Returns false if unavailable, busy, `partition` is empty, `pcm` is empty,
   * or task startup fails.
   */
  static start(partition: string, pcm: Uint8Array): boolean {
    if (partition.length === 0 || pcm.length === 0) return false;
    if (typeof __gea_SpeakerEmbedding === 'undefined') return false;
    return __gea_SpeakerEmbedding.start(partition, pcm);
  }

  /**
   * Collects the finished embedding result, or null while idle or running.
   * Each completed run is returned once.
   */
  static poll(): SpeakerEmbeddingResult | null {
    if (typeof __gea_SpeakerEmbedding === 'undefined') return null;
    const status = __gea_SpeakerEmbedding.poll();
    if (status === 0) return null;
    const embedding: number[] = [];
    if (status > 0) {
      const length = __gea_SpeakerEmbedding.embeddingLength();
      for (let i = 0; i < length; i++) embedding.push(__gea_SpeakerEmbedding.embeddingAt(i));
    }
    return {
      ok: status > 0,
      embedding,
      error: status > 0 ? '' : __gea_SpeakerEmbedding.lastError(),
      loadMs: __gea_SpeakerEmbedding.lastLoadMs(),
      preprocessMs: __gea_SpeakerEmbedding.lastPreprocessMs(),
      inferMs: __gea_SpeakerEmbedding.lastInferMs(),
    };
  }

  /**
   * Releases the loaded model, its flash mapping, and scratch buffers. If a run
   * is currently executing, release is deferred until the task exits.
   */
  static unload(): void {
    if (typeof __gea_SpeakerEmbedding === 'undefined') return;
    __gea_SpeakerEmbedding.unload();
  }
}
