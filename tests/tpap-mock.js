// In-process TPAP peer, for synthetic loopback fixtures only. The peer
// computes the verifier side independently from the OpenSSL C client.
"use strict";
const crypto=require("node:crypto");
const assert=require("node:assert/strict");
const concat=(...parts)=>Buffer.concat(parts);
const sha=(...parts)=>crypto.createHash("sha256").update(concat(...parts)).digest();
const hmac=(key,msg)=>crypto.createHmac("sha256",key).update(msg).digest();
const hkdf=(secret,salt,info,n)=>Buffer.from(crypto.hkdfSync("sha256",secret,salt,info,n));
const field=0xffffffff00000001000000000000000000000000ffffffffffffffffffffffffn;
const order=0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551n;
const unpack=b=>BigInt("0x"+b.toString("hex"));
const pack=v=>Buffer.from(v.toString(16).padStart(64,"0"),"hex");
const mod=a=>(a%field+field)%field;
function inverse(a) {
    let u=mod(a),v=field,x=1n,y=0n;
    while(v) {
        const q=u/v;
        [x,y]=[y,x-q*y]; [u,v]=[v,u-q*v];
    }
    assert.equal(u,1n);
    return mod(x);
}
function point(b) {
    const raw=crypto.ECDH.convertKey(b,"prime256v1",undefined,undefined,"uncompressed");
    return [unpack(raw.subarray(1,33)),unpack(raw.subarray(33))];
}
function add(a,b) {
    if (!a || !b) return a||b;
    const [x,y]=a,[u,v]=b;
    if (x===u && y!==v) return null;
    const slope=mod(x===u ? (3n*x*x-3n)*inverse(2n*y) : (v-y)*inverse(u-x));
    const r=mod(slope*slope-x-u);
    return [r,mod(slope*(x-r)-y)];
}
function multiply(p,k) {
    let result=null;
    for (;k>0n;k>>=1n) {
        if (k&1n) result=add(result,p);
        p=add(p,p);
    }
    return result;
}
const bytes=p=>concat(Buffer.of(4),pack(p[0]),pack(p[1]));
const G=point(Buffer.from("036b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296","hex"));
const M=point(Buffer.from("02886e2f97ace46e55ba9dd7242579f2993b64e16ef3dcab95afd497333d8fa12f","hex"));
const N=point(Buffer.from("03d8bbd6c639c62937b04d997f38c3770719c629d7014d49a24b4f98baa1292b49","hex"));
const b64=b=>b.toString("base64");
const peers=new Map();
let proofs=0;
function respond({id,raw,path,res,send,user,password,answer}) {
    if (path==="/app/handshake1") { res.statusCode=403; return res.end(); }
    if (path==="/app") { assert.equal(id,53); return send({error_code:1003}); }
    const success=result=>send({error_code:0,result});
    const peer=peers.get(id);
    if (path==="/") {
        const {method,params}=JSON.parse(raw);
        assert.equal(method,"login");
        if (params.sub_method==="discover") {
            assert.deepEqual(Object.keys(params),["sub_method"]);
            if (id===53) { res.statusCode=403; return res.end(); }
            return success({tpap:{tls:id===54?2:0,port:80,pake:["2"]}});
        }
        if (params.sub_method==="pake_register") {
            assert.equal(params.passcode_type,"userpw");
            assert.deepEqual(params.encryption,["aes_128_ccm"]);
            assert.deepEqual(params.cipher_suites,[1]);
            assert.equal(params.username,crypto.createHash("md5").update("admin").digest("hex"));
            const cred=id===52?user+"/"+password:crypto.createHash("sha1").update(password).digest("hex");
            const salt=crypto.randomBytes(16),nonce=crypto.randomBytes(32);
            const secret=crypto.pbkdf2Sync(cred,salt,10000,80,"sha256");
            const w0=unpack(secret.subarray(0,40))%order,w1=unpack(secret.subarray(40))%order;
            const y=unpack(crypto.randomBytes(32))%(order-1n)+1n;
            const Y=bytes(add(multiply(G,y),multiply(N,w0)));
            const ctx=sha(Buffer.from("PAKE V1"),Buffer.from(params.user_random,"base64"),nonce);
            peers.set(id,{w0,w1,y,Y,ctx,reads:0,plug:id===52,state:{device_on:true,brightness:35}});
            const result={dev_random:b64(nonce),dev_salt:b64(salt),dev_share:b64(Y),
                cipher_suites:1,encryption:"aes_128_ccm",iterations:id===56?100001:10000};
            if (id!==52) result.extra_crypt={type:"password_shadow",params:{passwd_id:2}};
            return success(result);
        }
        assert.equal(params.sub_method,"pake_share");
        assert.ok(peer && !peer.key && id!==56); proofs++;
        const {w0,w1,y,Y,ctx}=peer;
        const X=Buffer.from(params.user_share,"base64");
        const Z=bytes(multiply(add(point(X),multiply(M,order-w0)),y));
        const V=bytes(multiply(G,y*w1%order));
        const parts=[ctx,Buffer.alloc(0),Buffer.alloc(0),bytes(M),bytes(N),X,Y,Z,V,pack(w0)];
        const master=sha(...parts.map(b=>{
            const len=Buffer.alloc(8); len.writeBigUInt64LE(BigInt(b.length)); return concat(len,b);
        }));
        const confirm=hkdf(master,"","ConfirmationKeys",64),secret=hkdf(master,"","SharedKey",32);
        assert.equal(params.user_confirm,b64(hmac(confirm.subarray(0,32),Y)));
        const expected=hmac(confirm.subarray(32),X);
        if (id===55) expected[0]^=1;
        peer.key=hkdf(secret,"tp-kdf-salt-aes128-key","tp-kdf-info-aes128-key",16);
        peer.nonce=hkdf(secret,"tp-kdf-salt-aes128-iv","tp-kdf-info-aes128-iv",12);
        peer.seq=0x8956aa01;
        return success({dev_confirm:b64(expected),stok:"peer-"+id,start_seq:peer.seq});
    }
    assert.ok(id!==55 && id!==56);
    assert.equal(path,"/stok=peer-"+id+"/ds");
    assert.equal(raw.readUInt32BE(),peer.seq++);
    const seq=raw.subarray(0,4),nonce=concat(peer.nonce.subarray(0,8),seq);
    const d=crypto.createDecipheriv("aes-128-ccm",peer.key,nonce,{authTagLength:16});
    d.setAuthTag(raw.subarray(-16));
    const clear=concat(d.update(raw.subarray(4,-16)),d.final());
    const reply=Buffer.from(JSON.stringify(answer(peer,JSON.parse(clear),id)));
    const e=crypto.createCipheriv("aes-128-ccm",peer.key,nonce,{authTagLength:16});
    const body=concat(e.update(reply),e.final()),tag=e.getAuthTag();
    if (id===57) tag[0]^=1;
    send(concat(seq,body,tag));
}
module.exports={respond,proofs:()=>proofs};
