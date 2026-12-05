#!/usr/bin/env python3
"""VOICEVOX API を使用して LittleFS 用の 16kHz / Mono WAV 音声を一括生成するスクリプト（標準ライブラリのみ動作）。"""

import argparse
import json
import urllib.parse
import urllib.request
from pathlib import Path

VOICEVOX_URL = "http://127.0.0.1:50021"
SPEAKER_ID = 2  # 例: 四国めたん(ノーマル)=2, 春日部つむぎ=8, 雨晴はう=10 など好みの話者IDに変更
REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_OUT_DIR = REPO_ROOT / "data"

# ファームウェア (AudioLipsync::playRandomMaidVoice) が参照するボイスセット:
# (ファイル名プレフィックス, テキスト, 話速, ピッチ, 抑揚)
MAID_VOICE_PHRASES = [
    # 萌え萌えきゅん！ (moe_0.wav .. moe_9.wav)
    ("moe_0", "萌え萌え、きゅん！", 1.05, 0.03, 1.35),
    ("moe_1", "ご主人様、萌え萌えきゅんですよっ！", 1.08, 0.04, 1.40),
    ("moe_2", "いきますよーっ、萌え萌え、きゅーん！", 1.10, 0.05, 1.45),
    ("moe_3", "愛情たっぷり、萌え萌えきゅんっ！", 1.04, 0.03, 1.35),
    ("moe_4", "えへへ、萌え萌え、きゅんっ！", 1.06, 0.04, 1.38),
    ("moe_5", "とびっきりの魔法をかけますね、萌え萌えきゅん！", 1.05, 0.03, 1.35),
    ("moe_6", "せーのっ、萌え萌え、きゅん！", 1.10, 0.05, 1.42),
    ("moe_7", "ご主人様に届けっ、萌え萌えきゅん！", 1.08, 0.04, 1.40),
    ("moe_8", "心を込めて、萌え萌え、きゅんっ！", 1.02, 0.03, 1.32),
    ("moe_9", "きらきらになーれっ、萌え萌えきゅん！", 1.09, 0.05, 1.42),
    # おいしくなーれ！ (oishiku_0.wav .. oishiku_9.wav)
    ("oishiku_0", "おいしくなーれ、萌え萌えきゅん！", 1.05, 0.03, 1.35),
    ("oishiku_1", "もっともっと、おいしくなーれっ！", 1.08, 0.04, 1.40),
    ("oishiku_2", "ご主人様のオムライス、おいしくなーれ！", 1.04, 0.03, 1.35),
    ("oishiku_3", "魔法のおまじない、おいしくなーれっ！", 1.06, 0.04, 1.38),
    ("oishiku_4", "あまくてハッピー、おいしくなーれ！", 1.07, 0.04, 1.40),
    ("oishiku_5", "えいっ、おいしくなーれ、きゅんっ！", 1.10, 0.05, 1.45),
    ("oishiku_6", "笑顔がいっぱい、おいしくなーれ！", 1.05, 0.03, 1.35),
    ("oishiku_7", "仕上げの魔法ですよ、おいしくなーれっ！", 1.06, 0.04, 1.38),
    ("oishiku_8", "大好きを込めて、おいしくなーれ！", 1.03, 0.03, 1.34),
    ("oishiku_9", "世界一おいしくなーれ、萌え萌えきゅんっ！", 1.09, 0.05, 1.44),
]

# 会話カテゴリ別プリセット (--preset legacy 指定時)
LEGACY_PHRASES = [
    ("greet_0", "ご主人様、おはようございます！今日もいいお天気ですね。", 1.05, 0.02, 1.2),
    ("greet_1", "お疲れ様です、ご主人様。お茶を淹れましょうか？", 0.98, 0.0, 1.1),
    ("greet_2", "おかえりなさいませ！ずっとお待ちしておりました。", 1.08, 0.03, 1.3),
    ("joy_0", "えへへ、なんだか照れてしまいますね。", 1.05, 0.04, 1.3),
    ("joy_1", "わぁ、ありがとうございます！とっても嬉しいです！", 1.12, 0.05, 1.4),
    ("joy_2", "ご主人様に褒めていただけて、幸せですっ。", 1.02, 0.03, 1.25),
    ("trouble_0", "ひゃっ！？び、びっくりしましたぁ……。", 1.15, 0.06, 1.5),
    ("trouble_1", "あわわ、目が回ってしまいます〜！", 1.08, 0.04, 1.4),
    ("trouble_2", "もう、いたずらはダメですよ、ご主人様。", 0.95, -0.01, 1.15),
    ("mono_0", "ふぁ……なんだか少し、眠くなってきました……。", 0.82, -0.02, 0.85),
    ("mono_1", "お掃除の次は、お洗濯をして……ふふっ。", 0.95, 0.01, 1.05),
    ("mono_2", "ご主人様、お仕事お忙しいのかなぁ……。", 0.90, 0.0, 0.95),
]


def post_json(url: str, body: bytes = b"", headers: dict[str, str] | None = None, timeout: int = 30) -> bytes:
    req = urllib.request.Request(url, data=body, headers=headers or {}, method="POST")
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--url", default=VOICEVOX_URL, help="VOICEVOX Engine URL")
    parser.add_argument("--speaker", type=int, default=SPEAKER_ID, help="VOICEVOX Speaker ID")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="WAV 出力先ディレクトリ")
    parser.add_argument(
        "--preset",
        choices=("maid", "legacy"),
        default="maid",
        help="生成するセリフセット (maid: moe/oishiku 各10種, legacy: 旧4カテゴリ12種)",
    )
    return parser.parse_args()


def main() -> None:
    args = parse_args()
    base_url = args.url.rstrip("/")
    phrases = MAID_VOICE_PHRASES if args.preset == "maid" else LEGACY_PHRASES
    args.out_dir.mkdir(parents=True, exist_ok=True)

    for name, text, speed, pitch, intonation in phrases:
        q_params = urllib.parse.urlencode({"text": text, "speaker": args.speaker})
        query_bytes = post_json(f"{base_url}/audio_query?{q_params}", timeout=30)
        query = json.loads(query_bytes.decode("utf-8"))
        query["speedScale"] = speed
        query["pitchScale"] = pitch
        query["intonationScale"] = intonation
        query["outputSamplingRate"] = 16000  # 16kHz出力指定
        query["outputStereo"] = False        # モノラル指定

        s_params = urllib.parse.urlencode({"speaker": args.speaker})
        wav_bytes = post_json(
            f"{base_url}/synthesis?{s_params}",
            body=json.dumps(query).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            timeout=60,
        )

        out_path = args.out_dir / f"{name}.wav"
        out_path.write_bytes(wav_bytes)
        print(f"Generated: {out_path} ({len(wav_bytes) // 1024} KB)")


if __name__ == "__main__":
    main()
