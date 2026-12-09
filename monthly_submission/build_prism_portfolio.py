"""Build the A4 portfolio using stills extracted from the December video."""
from pathlib import Path

from PIL import Image
from reportlab.lib.colors import HexColor
from reportlab.lib.pagesizes import A4
from reportlab.lib.utils import ImageReader
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "output/pdf"
STILLS = ROOT / "tmp/pdfs"
DEST = OUT / "LE3C_10_サクラ_タイキ_Prism_Passage_12月ポートフォリオ_動画反映版.pdf"
for name, face in [("JP", "YuGothM.ttc"), ("JPB", "YuGothB.ttc")]:
    pdfmetrics.registerFont(TTFont(name, f"C:/Windows/Fonts/{face}", subfontIndex=0))
w, h = A4
m, r = 43, w - 43
width = r - m
ink, teal, gray, rule, paper = "#211936", "#563786", "#514861", "#C9BDD8", "#FAF8FC"
c = canvas.Canvas(str(DEST), pagesize=A4, pageCompression=1)
c.setTitle("PRISM PASSAGE | 月次提出ポートフォリオ")
c.setAuthor("サクラ タイキ")


def txt(x, y, s, size=11, font="JP", color=ink):
    c.setFillColor(HexColor(color))
    c.setFont(font, size)
    c.drawString(x, h - y, s)


def lines(x, y, copy, size=11, lead=20):
    for i, s in enumerate(copy):
        txt(x, y + i * lead, s, size)


def box(x, y, sw, sh, color):
    c.setFillColor(HexColor(color))
    c.rect(x, h-y-sh, sw, sh, fill=1, stroke=0)


def line(y, x=m, end=r):
    c.setStrokeColor(HexColor(rule))
    c.setLineWidth(.65)
    c.line(x, h-y, end, h-y)


def photo(second, y, label="", x=m, sw=width):
    with Image.open(STILLS / f"dec-{second}.jpg") as img:
        sh = sw * img.height / img.width
        c.drawImage(ImageReader(img), x, h-y-sh, sw, sh)
    if label:
        txt(x, y + sh + 15, label, 9, color=gray)


def start(n, label):
    box(0, 0, w, h, paper)
    box(m, 42, 26, 4, teal)
    txt(m+36, 46, label, 10, "Helvetica-Bold", teal)
    txt(r-30, 46, f"{n:02} / 04", 9, "Helvetica", gray)
    line(59)


def end():
    line(797)
    txt(m, 816, "LE3C_10  サクラ タイキ", 9)
    txt(r-93, 816, "PRISM PASSAGE", 9, "Helvetica-Bold", teal)
    c.showPage()


start(1, "GAME WORKS  /  DECEMBER 2026")
txt(m-4, 154, "PRISM", 102, "Helvetica-Bold")
txt(m-4, 241, "PASSAGE", 102, "Helvetica-Bold")
txt(m, 276, "2.5D 横スクロールアクション", 17, "JPB", teal)
photo(1, 308, "12月提出動画  00:01  ／  タイトル画面")
txt(m, 658, "サクラ タイキ", 31, "JPB")
txt(m, 686, "LE3C_10  ／  個人制作  ／  2026年12月 月次提出", 11)
line(709)
lines(m, 733, ["足場を渡り、敵をかわし、コースの出口へ。",
               "仕掛けを見極めながら進む、2.5D横スクロールアクションです。"])
end()

start(2, "01   PROFILE / GAME")
txt(m, 114, "自己紹介と作品概要", 30, "JPB")
txt(m, 159, "サクラ タイキ", 20, "JPB")
txt(r-146, 156, "LE3C_10  ／  個人制作", 11, color=teal)
lines(m, 190, ["ゲームプログラミングを学びながら、ゲーム本編とステージを作るための",
               "編集機能を個人で制作しています。『PRISM PASSAGE』では、",
               "足場や仕掛けを置き、実際に操作してコースを確かめてきました。"])
photo(23, 258, "00:23  ／  足場の切れ目や敵を見ながら、右へ進む")
txt(m, 581, "ゴールまでの道を見つける", 18, "JPB")
lines(m, 610, ["足場を渡って敵や障害物をかわし、出口を目指します。",
               "鍵が必要なコースでは、そのまま出口へ向かうだけではクリアできません。",
               "上の足場にも目を向け、どこから鍵を取りに行くか考えるのが見どころです。"])
line(688)
txt(m, 717, "使用技術", 12, "JPB", teal)
txt(m + 105, 717, "C++  /  DirectX 12  /  HLSL  /  ImGui  /  JSON", 12, "Helvetica-Bold")
end()

start(3, "02   COURSE GUIDE")
txt(m, 114, "鍵を拾って、出口へ", 30, "JPB")
lines(m, 151, ["動画後半では、鍵のあるコースに挑戦します。",
               "画面上部の案内が変わるので、途中から見ても次に何をするか分かります。"])
for sec, y, title, copy in [
    (48, 211, "01  走る前に、コースを下見", ["開始前のプレビューで、足場と", "出口の位置を見渡せます。"]),
    (69, 395, "02  上の足場へ、鍵を探しに", ["プレイ中は画面上部に「鍵を拾え」。", "敵を避けつつ、上の足場へ移ります。"]),
    (80, 579, "03  鍵を取ったら出口へ", ["案内が「ゴールを目指せ」に変化。", "出口までのルートに集中できます。"]),
]:
    line(y-17)
    photo(sec, y, f"01:{sec-60:02d}" if sec >= 60 else f"00:{sec:02d}", sw=278)
    txt(m+294, y+48, title, 13, "JPB")
    lines(m+294, y+76, copy, 10, 18)
end()

start(4, "03   PRESENTATION")
txt(m, 114, "遊ぶ前と、ゴールしたあと", 29, "JPB")
lines(m, 151, ["仕掛けを知ってから走り出すことと、走ったあとに結果が残ること。",
               "コースを操作する場面だけでなく、その前後の画面も作りました。"])
photo(6, 203, "00:06  ／  仕掛けの紹介", sw=280)
txt(m+298, 247, "仕掛けを先に見せる", 14, "JPB")
lines(m+298, 275, ["「崩れる床」は、見た目と", "乗ったときの反応を、", "走り始める前に紹介します。"], 10, 18)
line(392)
photo(37, 412, "00:37  ／  クリアタイムとベストタイムを表示")
txt(m, 727, "もう一度走る目安を残す", 16, "JPB")
lines(m, 754, ["クリアした瞬間は紙吹雪で伝え、そのあとに今回のタイムとベストタイムを並べます。",
               "次はどこで短縮できそうか、走り終わったあとに振り返れます。"], 10, 17)
end()
c.save()
