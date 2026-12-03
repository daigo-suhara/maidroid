import os
import requests

VOICEVOX_URL = "http://127.0.0.1:50021"
SPEAKER_ID = 2  # 例: 四国めたん(ノーマル)=2, 春日部つむぎ=8, 雨晴はう=10 など好みの話者IDに変更
OUT_DIR = "./data"

# カテゴリ別のセリフリスト: (ファイル名プレフィックス, テキスト, 話速, ピッチ, 抑揚)
PHRASES = [
    # Greeting (挨拶)
    ("greet_0", "ご主人様、おはようございます！今日もいいお天気ですね。", 1.05, 0.02, 1.2),
    ("greet_1", "お疲れ様です、ご主人様。お茶を淹れましょうか？", 0.98, 0.0, 1.1),
    ("greet_2", "おかえりなさいませ！ずっとお待ちしておりました。", 1.08, 0.03, 1.3),
    # Joy (喜び・撫でられた時)
    ("joy_0", "えへへ、なんだか照れてしまいますね。", 1.05, 0.04, 1.3),
    ("joy_1", "わぁ、ありがとうございます！とっても嬉しいです！", 1.12, 0.05, 1.4),
    ("joy_2", "ご主人様に褒めていただけて、幸せですっ。", 1.02, 0.03, 1.25),
    # Trouble (困惑・つつかれた/揺らされた時)
    ("trouble_0", "ひゃっ！？び、びっくりしましたぁ……。", 1.15, 0.06, 1.5),
    ("trouble_1", "あわわ、目が回ってしまいます〜！", 1.08, 0.04, 1.4),
    ("trouble_2", "もう、いたずらはダメですよ、ご主人様。", 0.95, -0.01, 1.15),
    # Monologue (独り言・放置時)
    ("mono_0", "ふぁ……なんだか少し、眠くなってきました……。", 0.82, -0.02, 0.85),
    ("mono_1", "お掃除の次は、お洗濯をして……ふふっ。", 0.95, 0.01, 1.05),
    ("mono_2ｆ", "ご主人様、お仕事お忙しいのかなぁ……。", 0.90, 0.0, 0.95),
]

os.makedirs(OUT_DIR, exist_ok=True)

for name, text, speed, pitch, intonation in PHRASES:
    # 1. AudioQuery 生成
    r1 = requests.post(f"{VOICEVOX_URL}/audio_query", params={"text": text, "speaker": SPEAKER_ID})
    r1.raise_for_status()
    query = r1.json()
    query["speedScale"] = speed
    query["pitchScale"] = pitch
    query["intonationScale"] = intonation
    query["outputSamplingRate"] = 16000  # 16kHz出力指定
    query["outputStereo"] = False        # モノラル指定

    # 2. WAV 合成
    r2 = requests.post(f"{VOICEVOX_URL}/synthesis", params={"speaker": SPEAKER_ID}, json=query)
    r2.raise_for_status()

    # 3. 保存確認（16bit PCM 16kHz Mono）
    out_path = os.path.join(OUT_DIR, f"{name}.wav")
    with open(out_path, "wb") as f:
        f.write(r2.content)
    print(f"Generated: {out_path} ({len(r2.content) // 1024} KB)")
