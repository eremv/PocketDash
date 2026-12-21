// Protocol peer for the native test client. Only listens on loopback.
"use strict";
const assert = require("node:assert/strict");
const tpap=require("./tpap-mock");
const http = require("node:http");
const crypto = require("node:crypto");
const {spawn} = require("node:child_process");
const sha = (type, ...parts) => parts.reduce((h, v) => h.update(v), crypto.createHash(type)).digest();
const hash = (...parts) => sha("sha256", ...parts);
const user = "device@example.invalid", password = "demo-only";
const digest = hash(sha("sha1", user), sha("sha1", password));
const encoded = v => Buffer.from(sha("sha1",v).toString("hex")).toString("base64");
const join = (...parts) => Buffer.concat(parts);
const cipher = (fn, key, iv, body) => {
    const c=fn("aes-128-cbc", key, iv);
    return join(c.update(body), c.final());
};
const ok = result => ({error_code:0, result});
const peers = new Map();
let changes = 0, addressReads = 0;
function answer(peer, req, id) {
    const lamp = !peer.plug;
    assert.ok(req.request_time_milis > 0);
    if (req.method === "login_device") {
        assert.equal(req.params.username,encoded(user));
        return req.params.password2 === encoded(password) ? ok({token:"mockToken"}) : {error_code:-1501};
    }
    assert.ok(req.terminal_uuid);
    if (req.method === "get_device_info") {
        peer.reads++;
        return ok({device_id:(id===47 && peer.reads>1) || (id===49 && ++addressReads>1) ? "another" : "device-"+id,
            type:lamp ? "SMART.TAPOBULB" : "SMART.TAPOPLUG",
            model:id===44?"P110":lamp?"L530":"P115", ...peer.state});
    }
    if (req.method === "get_energy_usage") {
        assert.ok(peer.plug);
        if (id===46) return {error_code:-1002};
        return ok({current_power:peer.state.device_on ? 8962 : 0,today_energy:1250,month_energy:9800});
    }
    if (req.method === "get_current_power") {
        assert.equal(id,46);
        return ok({current_power:9});
    }
    assert.equal(req.method,"set_device_info");
    assert.ok(peer.reads>=2 && [41,42,48,51,52].includes(id));
    assert.equal(Object.keys(req.params).length,1);
    if ("brightness" in req.params) assert.ok(lamp && peer.state.device_on);
    else assert.equal(typeof req.params.device_on,"boolean");
    changes++;
    if (id!==48) Object.assign(peer.state,req.params);
    return {error_code:0};
}
function serve(req,res,raw) {
    const id=Number(req.headers["x-mock-device"].split(".").pop());
    const url=new URL(req.url,"http://localhost");
    const path=url.pathname;
    const send=data=>res.end(Buffer.isBuffer(data)?data:JSON.stringify(data));
    if (id===43) { res.destroy(); return; }
    if (id>=51) return tpap.respond({id,raw,path,res,send,user,password,answer});
    if (path==="/") { res.statusCode=404; return res.end(); }
    const plug=[42,44,46,48].includes(id);
    if (plug && path==="/app/handshake1") { res.statusCode=404; return res.end(); }
    const outer=plug?JSON.parse(raw):null;
    if (path==="/app/handshake1" || (plug && outer.method==="handshake")) {
        const peer={plug,reads:0,state:{device_on:true,brightness:65}};
        peers.set(id,peer);
        res.setHeader("Set-Cookie",(plug?"SESSIONID=":"TP_SESSIONID=")+"session-"+id+"; Path=/; HttpOnly");
        if (plug) {
            const secret=crypto.randomBytes(32);
            peer.key=secret.subarray(0,16); peer.iv=secret.subarray(16);
            const key=crypto.publicEncrypt({key:outer.params.key,padding:crypto.constants.RSA_PKCS1_PADDING},secret);
            return send(ok({key:key.toString("base64")}));
        }
        assert.equal(raw.length,16);
        const nonce=crypto.randomBytes(16), material=join(raw,nonce,digest);
        peer.proof=hash(nonce,raw,digest); peer.key=hash("lsk",material).subarray(0,16);
        peer.sign=hash("ldk",material).subarray(0,28);
        const full=hash("iv",material);
        peer.prefix=full.subarray(0,12); peer.seq=full.readInt32BE(28);
        return send(join(nonce,hash(material)));
    }
    assert.equal(req.headers.cookie,"TP_SESSIONID=session-"+id);
    const peer=peers.get(id);
    if (path==="/app/handshake2") {
        assert.deepEqual(raw,peer.proof); peer.ready=true; return res.end();
    }
    if (plug) {
        assert.equal(outer.method,"securePassthrough");
        const request=JSON.parse(cipher(crypto.createDecipheriv,peer.key,peer.iv,Buffer.from(outer.params.request,"base64")));
        if (request.method!=="login_device") assert.equal(url.searchParams.get("token"),"mockToken");
        const response=Buffer.from(JSON.stringify(answer(peer,request,id)));
        return send(ok({response:cipher(crypto.createCipheriv,peer.key,peer.iv,response).toString("base64")}));
    }
    assert.ok(peer.ready);
    assert.equal(path,"/app/request");
    peer.seq=(peer.seq+1)|0;
    assert.equal(url.searchParams.get("seq"),String(peer.seq));
    const seq=Buffer.alloc(4); seq.writeInt32BE(peer.seq);
    const iv=join(peer.prefix,seq), body=raw.subarray(32);
    assert.deepEqual(raw.subarray(0,32),hash(peer.sign,seq,body));
    const request=JSON.parse(cipher(crypto.createDecipheriv,peer.key,iv,body));
    const response=Buffer.from(JSON.stringify(answer(peer,request,id)));
    const enc=cipher(crypto.createCipheriv,peer.key,iv,response);
    const signature=hash(peer.sign,seq,enc);
    if (id===45) signature[0]^=1;
    send(join(signature,enc));
}
const server=http.createServer((req,res)=>{
    const chunks=[];
    req.on("data",buf=>chunks.push(buf));
    req.on("end",()=>serve(req,res,Buffer.concat(chunks)));
});
server.listen(0,"127.0.0.1",()=>{
    const child=spawn("./build/test-tapo",[],{stdio:"inherit",env:{...process.env,PD_MOCK_PORT:String(server.address().port)}});
    child.on("exit",code=>{
        server.close();
        assert.equal(code,0);
        assert.equal(changes,6);
        assert.equal(tpap.proofs(),8);
        console.log("PASS: encrypted Tapo requests, cookies, signatures, login and no duplicate writes");
    });
});
