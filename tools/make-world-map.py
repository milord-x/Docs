import json,sys,math,re
A="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-"
def enc(pts):
  o='';px=py=0
  for x,y in pts:
    dx=x-px;dy=y-py;px=x;py=y
    nx=(dx<<1)^(dx>>63);ny=(dy<<1)^(dy>>63)
    n=(nx+ny)*(nx+ny+1)//2+ny
    while n>31: o+=A[(n&31)|32];n>>=5
    o+=A[n]
  return o
def q(r):
  p=[]
  for x,y in r:
    t=(round(x*100),round(y*100))
    if not p or p[-1]!=t: p.append(t)
  if len(p)>1 and p[0]==p[-1]: p.pop()
  return p
def dp(r,e):
  if len(r)<3: return r
  (x0,y0),(x1,y1)=r[0],r[-1];m=0;k=0;L=math.hypot(x1-x0,y1-y0)
  for i in range(1,len(r)-1):
    x,y=r[i]
    d=abs((x1-x0)*(y0-y)-(x0-x)*(y1-y0))/L if L else math.hypot(x-x0,y-y0)
    if d>m:m=d;k=i
  if m<=e: return [r[0],r[-1]]
  return dp(r[:k+1],e)[:-1]+dp(r[k:],e)
def rings(f):
  g=f['geometry'];ps=g['coordinates'] if g['type']=='MultiPolygon' else [g['coordinates']]
  return [r for p in ps for r in p]
a=json.load(open(sys.argv[1]))['features'];b=json.load(open(sys.argv[2]))['features']
key=lambda f:f['properties']['ADM0_A3']
have={key(f) for f in a}
extra={'US':'USA|US|U.S.|America|Соединённые Штаты Америки|Соединенные Штаты','GB':'UK|Great Britain|Britain|England|Великобритания|Англия|Соединённое Королевство','RU':'Russian Federation|РФ|Российская Федерация','KR':'South Korea|Korea, Republic of|Korea|Южная Корея|Корея','KP':'North Korea|Северная Корея|КНДР','CZ':'Czech Republic|Czechia|Чехия','CI':'Ivory Coast|Кот-д’Ивуар|Кот д Ивуар','MM':'Burma|Myanmar|Бирма|Мьянма','AE':'UAE|ОАЭ','KG':'Киргизия|Кыргызстан|Kyrgyz Republic','BY':'Беларусь|Белоруссия|Byelorussia','MD':'Молдова|Молдавия|Republic of Moldova','TM':'Туркмения|Туркменистан','MK':'Macedonia|Македония','CD':'DR Congo|DRC|Congo, Dem. Rep.|ДР Конго|Zaire','CG':'Congo|Congo, Rep.|Конго','SZ':'Swaziland|Свазиленд','TR':'Turkey|Турция|Türkiye','NL':'Holland|Голландия|Netherlands','VN':'Viet Nam|Вьетнам','LA':'Laos|Лаос','SY':'Syria|Сирия','IR':'Iran|Иран','VE':'Venezuela|Венесуэла','BO':'Bolivia|Боливия','TZ':'Tanzania|Танзания','CN':'China|КНР|Китай',"CV":'Cape Verde','TL':'East Timor','VA':'Vatican|Ватикан','KZ':'Қазақстан|Qazaqstan','UZ':'Oʻzbekiston','BN':'Brunei Darussalam','PS':'Palestine|Палестина','TW':'Taiwan|Тайвань','HK':'Hong Kong','MO':'Macau|Macao','DK':'Дания','CM':'Cameroun'}
n=0
for f in sorted(a+[f for f in b if key(f) not in have],key=lambda f:f['properties']['NAME_EN'] or ''):
  p=f['properties'];small=key(f) not in have
  if p['NAME']=='Antarctica': continue
  i2=p['ISO_A2_EH'];i2='' if i2=='-99' else i2; i3=p['ISO_A3_EH'];i3='' if i3=='-99' else i3
  nm=[]
  for k in('NAME_EN','NAME_RU','NAME','NAME_LONG','ADMIN','FORMAL_EN','NAME_DE','NAME_FR','NAME_ES','NAME_IT','NAME_PT','NAME_TR','NAME_UK','NAME_PL'):
    v=p.get(k)
    if v and v not in nm: nm.append(v)
  for v in extra.get(i2,'').split('|'):
    if v and v not in nm: nm.append(v)
  rs=[]
  for r in rings(f):
    if small:
      k=len(r)//2
      if len(r)>8: r=dp(r[:k+1],.05)[:-1]+dp(r[k:],.05)
    t=q(r)
    if len(t)>=3: rs.append(enc(t))
  if not rs: continue
  print(i2,i3,'|'.join(x.replace(';',',') for x in nm),','.join(rs),sep=';');n+=1
print(n,file=sys.stderr)
