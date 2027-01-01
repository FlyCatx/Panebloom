// 仅从本地载入已安装的模型，标准输出只写 IPC 帧。
import {BatchTranslator, TranslatorBacking} from './package/translator.js';
import fs from 'node:fs';
import {createHash} from 'node:crypto';
const [version,...lines]=fs.readFileSync(0,'utf8').split('\n');
const text=lines.join('\n');
if(version!=='1'||!text||Buffer.byteLength(text)>2048)process.exit(2);
const pair=process.argv[2]||(/[\u3400-\u9fff]/u.test(text)?'zhen':'enzh');
class Local extends TranslatorBacking {
  async loadModelRegistery(){
    const files={};
    for(const item of JSON.parse(fs.readFileSync('packs.json','utf8')))
      if(item.name.includes('.'+pair+'.'))files[item.name.split('.')[0]]={...item,expectedSha256Hash:item.hash};
    return [{from:pair.slice(0,2),to:pair.slice(2),files}];
  }
  async fetch(name,hash){
    const data=fs.readFileSync(name);
    if(createHash('sha256').update(data).digest('hex')!==hash)throw Error('Invalid pack');
    return data.buffer.slice(data.byteOffset,data.byteOffset+data.length);
  }
}
const translator=new BatchTranslator({workers:1},new Local({}));
try{
  const result=await translator.translate({from:pair.slice(0,2),to:pair.slice(2),text,html:false});
  const out=result.target.text.trim();
  if(!out||Buffer.byteLength(out)>8192)throw Error('Invalid result');
  fs.writeFileSync(1,'1\n'+out);
}finally{translator.delete()}
