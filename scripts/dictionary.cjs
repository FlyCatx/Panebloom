// 按常用词频和考试词表选取八万条不重复的英汉释义。
const fs=require('fs'),words=new Map();
for(const line of fs.readFileSync(process.argv[2],'utf8').split(/\r?\n/)){
  if(!/^[a-zA-Z][a-zA-Z'-]{0,47},/.test(line))continue;
  const row=Array.from(line.matchAll(/(?:^|,)("(?:[^"]|"")*"|[^,]*)/g),m=>m[1].replace(/^"|"$/g,'').replaceAll('""','"'));
  if(row.length!==13||!/\p{Script=Han}/u.test(row[3]))continue;
  const key=row[0].toLowerCase(),score=Math.min(+row[8]||1e7,+row[9]||1e7)-(row[7]?1e7:0)-(row[0]===key?1:0);
  if(!words.has(key)||score<words.get(key).score)
    words.set(key,{score,meaning:row[3].replace(/\\n|\t/g,' ').slice(0,600)});
}
const list=[...words].sort((a,b)=>a[1].score-b[1].score).slice(0,80000);
if(list.length!==80000)throw Error('Incomplete dictionary');
fs.writeFileSync(process.argv[3],list.map(([k,v])=>k+'\t'+v.meaning+'\n').sort().join(''));
