"""Generate the December technical guide with vector UML and flow diagrams."""
from pathlib import Path
from math import atan2, cos, sin
from PIL import Image
from reportlab.lib import colors
from reportlab.lib.pagesizes import A4
from reportlab.lib.utils import ImageReader
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas

root = Path(__file__).resolve().parents[1]
out = root / "output/pdf/LE3C_10_サクラ_タイキ_Prism_Passage_12月プログラム説明資料_UML付.pdf"
for font, file in [("JP", "YuGothM"), ("JB", "YuGothB")]:
    pdfmetrics.registerFont(TTFont(font, f"C:/Windows/Fonts/{file}.ttc", subfontIndex=0))
w,h = A4
c = canvas.Canvas(str(out), pagesize=A4)
c.setTitle("PRISM PASSAGE | 12月プログラム説明資料")
c.setAuthor("サクラ タイキ")
ink, violet, light, muted = "#211936", "#573685", "#EFE9F7", "#5E546A"

def text(x,y,s,size=11,font="JP",color=ink):
    assert x+pdfmetrics.stringWidth(s,font,size) <= 555, s
    c.setFillColor(colors.HexColor(color))
    c.setFont(font,size)
    c.drawString(x,h-y,s)

def line(x,y,xx,yy,color="#B6A8C9"):
    c.setStrokeColor(colors.HexColor(color))
    c.setLineWidth(.85)
    c.line(x,h-y,xx,h-yy)

def rect(x,y,a,b,fill,stroke=None):
    c.setFillColor(colors.HexColor(fill))
    if stroke: c.setStrokeColor(colors.HexColor(stroke))
    c.rect(x,h-y-b,a,b,fill=1,stroke=bool(stroke))

def polygon(points, fill, stroke=violet):
    p=c.beginPath()
    p.moveTo(points[0][0],h-points[0][1])
    for x,y in points[1:]: p.lineTo(x,h-y)
    p.close()
    c.setStrokeColor(colors.HexColor(stroke))
    c.setFillColor(colors.HexColor(fill))
    c.drawPath(p,fill=1,stroke=1)

def arrow(x,y,xx,yy,kind="flow"):
    angle=atan2(yy-y,xx-x)
    dx,dy=cos(angle),sin(angle)
    line(x,y,xx,yy,violet)
    if kind=="part":
        polygon([(x,y),(x+7*dx-4*dy,y+7*dy+4*dx),(x+14*dx,y+14*dy),
                 (x+7*dx+4*dy,y+7*dy-4*dx)],violet)
    else:
        polygon([(xx,yy),(xx-9*dx-4*dy,yy-9*dy+4*dx),
                 (xx-9*dx+4*dy,yy-9*dy-4*dx)],"#FFFFFF" if kind=="inherits" else violet)

def header(num,section,title,sub):
    rect(0,0,w,h,"#FCFAFE")
    rect(43,40,23,4,violet)
    text(76,45,section,10,"Helvetica-Bold",violet)
    text(518,45,f"{num:02} / 05",9,"Helvetica",muted)
    line(43,58,552,58)
    text(43,109,title,28,"JB")
    text(43,139,sub,11)

def end(ref):
    line(43,792,552,792)
    text(43,808,ref,8,"JP",muted)
    text(43,826,"LE3C_10  サクラ タイキ",8)
    text(471,826,"PRISM PASSAGE",9,"Helvetica-Bold",violet)
    c.showPage()

def shot(sec,x,y,width,label):
    with Image.open(root / "tmp/pdfs" / f"dec-{sec}.jpg") as img:
        height=width*img.height/img.width
        c.drawImage(ImageReader(img),x,h-y-height,width,height)
    text(x,y+height+15,label,9,"JP",muted)

def note(x,y,title,rows):
    text(x,y,title,15,"JB",violet)
    for j,row in enumerate(rows): text(x,y+26+j*19,row)

def klass(x,y,wide,name,rows=()):
    rect(x,y,wide,30+18*len(rows),"#FFFFFF",violet)
    rect(x,y,wide,27,light)
    text(x+8,y+18,name,10,"Helvetica-Bold")
    for i,row in enumerate(rows): text(x+8,y+40+17*i,row,8.6,"Helvetica")

header(1,"DECEMBER 2026  /  PROGRAM DESIGN","プログラム説明資料","2.5D 横スクロールアクション  ／  個人制作")
text(39,214,"PRISM PASSAGE",56,"Helvetica-Bold",ink)
shot(1,43,252,509,"12月提出動画 00:01  ／  タイトル画面")
note(43,580,"この資料で説明する範囲",[
    "ゲーム全体の構成、コース開始時の状態遷移、鍵とゴールの判定、",
    "今回のタイムとベストタイムを表示するまでの流れを扱います。"])
note(43,681,"制作環境",["C++ / DirectX 12 / HLSL / ImGui", "ステージ配置と調整値は JSON を使用。"])
end("対象：12月提出動画（約1分28秒）・ローカル master / d155a53")

header(2,"01   UML CLASS DIAGRAM","プレイ進行を支えるクラス","実際の所有関係と継承関係に絞ったクラス図。メンバー・操作は抜粋。")
klass(218,169,159,"IScene",["+ Update()", "+ Draw()"])
klass(218,250,159,"GameScene",["- stageEditor_", "+ Update()"])
klass(218,336,159,"StageEditor",["- gameFlowState_", "- clearPresentation_", "+ Update(Input*)"])
arrow(297,250,297,235,"inherits")
arrow(297,316,297,336,"part")
# Fan-out: filled diamonds at the owner, with one connector per property.
for sx,tx in [(234,122),(297,297),(360,470)]:
    arrow(sx,420,sx,453,"part")
    line(sx,453,tx,453,violet)
    line(tx,453,tx,490,violet)
klass(43,490,158,"StageObjectFactory",["+ Create(...) = 0"])
klass(211,490,172,"ClearPresentationController",["+ Start(...)", "+ Update(...)"])
klass(394,490,158,"EnemyBehavior",["+ Update(context) = 0"])
klass(43,586,158,"ModelStageObjectFactory",["+ Create(...)"])
klass(394,586,158,"ChaserBehavior",["+ Update(context)"])
arrow(122,586,122,538,"inherits")
arrow(470,586,470,538,"inherits")
text(53,471,"0..1",9,"Helvetica",muted)
text(304,471,"1",9,"Helvetica",muted)
text(479,471,"0..*",9,"Helvetica",muted)
note(43,681,"図の見方",["黒塗りのひし形：所有（値メンバーまたは unique_ptr）。白い三角：継承。",
    "敵には Walker と Flyer もあり、図では Chaser の継承だけを抜粋。"])
end("参照：GameScene.h / StageEditor.h / StageObjectFactory.h / EnemyBehavior.cpp")

header(3,"02   STATE TRANSITIONS","コース開始から操作解禁まで","GameFlowState で画面と更新対象を切り替える。通常の開始経路を抜粋。")
states=[
    ("Title","タイトル","開始入力でコース選択へ"),
    ("StageSelect","コース選択","選択したコースを確定"),
    ("GimmickGuide","仕掛け紹介","紹介を終えてコースへ"),
    ("IntroCamera","コースの下見","プレイヤーを開始位置に固定し、カメラだけを進める"),
    ("Countdown","開始カウント","カウント終了後に操作を解禁"),
    ("Playing","プレイ中","敵や仕掛けの更新とプレイヤー操作を処理"),
]
for i,(state,title,desc) in enumerate(states):
    y=170+i*62
    rect(43,y,174,42,light)
    text(53,y+17,state,11,"Helvetica-Bold",violet)
    text(53,y+33,title,9)
    text(242,y+24,desc,10)
    if i<5: arrow(130,y+42,130,y+62)
shot(48,43,557,318,"動画 00:48  ／  IntroCamera：コースを見渡す")
note(380,590,"下見中の制御",["通常の敵・仕掛け更新と", "プレイヤー更新は行わない。", "閲覧済みなら入力で", "下見を省略できる。"])
end("参照：StageEditor.cpp の Update / UpdateGameFlow、GameScene.cpp のカメラ処理")

header(4,"03   PLAY LOOP","鍵の取得からクリア表示まで","当たり判定の結果を、画面上の目標案内とクリア演出へつなぐ。")
shot(69,43,166,247,"動画 01:09  ／  鍵を拾え")
shot(80,305,166,247,"動画 01:20  ／  ゴールを目指せ")
for i,(label,desc) in enumerate([
    ("目標案内","有効な鍵付き扉があり、鍵を持っていない間だけ「鍵を拾え」を表示。"),
    ("接触判定","鍵に触れると所持数が変化し、「ゴールを目指せ」に切り替わる。"),
    ("ゴール到達","ゴール演出に入り、到達後はプレイ時間のフレーム加算を止める。"),
    ("クリア表示","記録を処理し、今回とベストの値を ClearPresentationController に渡す。"),
]):
    y=335+i*65
    rect(43,y,509,45,light)
    text(55,y+27,label,11,"JB")
    text(148,y+27,desc,9.5)
    if i<3: arrow(91,y+45,91,y+65)
shot(37,43,605,306,"動画 00:37  ／  今回のタイムとベストタイム")
note(366,637,"記録と表示を分ける",["進行側がプレイ時間と記録を扱い、","演出側は受け取った値を表示。","タイムは百分の一秒単位。"])
end("参照：StageEditor.cpp の UpdateGimmickCollisions / UpdateGoalFireworks / RecordCourseTime")

header(5,"04   STAGE DATA","配置データとプレイ中の状態","同じコースを読み直したとき、作成時の配置から始められるようにする。")
for y,label,desc in [
    (178,"ステージ JSON","タイル・配置物の種類、位置、回転、拡大率などを保存。"),
    (266,"StageEditor の配置データ","タイルと Placement を保持。読み込み時や Undo / Redo 後は描画物を再構築。"),
    (354,"プレイ中の状態","敵の実行時座標、落下床の振る舞いなどを配置とは別に管理。"),
]:
    rect(43,y,509,58,light)
    text(56,y+22,label,13,"JB",violet)
    text(56,y+43,desc,10)
arrow(294,236,294,266)
arrow(294,324,294,354)
note(43,468,"配置物を作る処理を切り出す",[
    "StageEditor は配置情報から生成用のデータを組み立て、Factory に渡します。",
    "モデルを読み込み、描画できる Object3d に整える処理は、具象 Factory の担当です。"])
line(43,540,552,540)
note(43,575,"敵を同じ入口で更新する",[
    "敵の種類ごとに動きは異なりますが、進行側は EnemyBehavior::Update を呼びます。",
    "プレイヤー位置や地形の問い合わせを渡し、結果として次の位置などを受け取ります。"])
line(43,648,552,648)
note(43,685,"調整値も別ファイルへ",[
    "プレイヤーと敵の調整値は、ステージの配置とは別の JSON から初期化時に読み込みます。"])
end("参照：StageEditor.cpp / StageObjectFactory.cpp / EnemyBehavior.h / GameplayTuning.h")
c.save()
