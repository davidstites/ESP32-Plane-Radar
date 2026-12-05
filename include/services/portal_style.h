#pragma once

namespace services::portal {

/** Dark theme for the setup portal; no external assets (the AP has no internet). */
constexpr char kPortalHeadHtml[] = R"css(<style>
.c,body{text-align:center;font-family:system-ui,-apple-system,sans-serif}
body{background:#0a0f0c;color:#d7f5e3;margin:0;padding:12px}
.wrap{text-align:left;max-width:460px;min-width:260px}
h1,h2,h3{color:#34d27b;font-weight:600}
a{color:#34d27b}a:hover{color:#7bf0ad}
input,select{background:#121b16;color:#d7f5e3;border:1px solid #2a3d32;padding:12px;font-size:1rem}
input:focus,select:focus{outline:2px solid #34d27b;border-color:#34d27b}
input[type=checkbox]{accent-color:#34d27b;width:1.25rem;height:1.25rem;vertical-align:middle;margin-right:8px}
button,input[type=submit]{background:#34d27b;color:#04110a;font-weight:700;line-height:3rem;border-radius:.6rem}
button.D{background:#e5534b;color:#fff}
.msg{background:#121b16;color:#d7f5e3;border-color:#2a3d32}
dt,td{color:#d7f5e3}
details.adv{margin:12px 0;padding:4px 12px;background:#121b16;border:1px solid #2a3d32;border-radius:.6rem}
details.adv summary{cursor:pointer;padding:10px 0;color:#8aa196;font-weight:600}
nav.pnav{display:flex;gap:8px;justify-content:center;margin:0 0 14px}
nav.pnav a{padding:8px 16px;border:1px solid #2a3d32;border-radius:.6rem;background:#121b16;text-decoration:none}
nav.pnav a.on{background:#34d27b;color:#04110a;font-weight:700}
</style>
<script>
// Top navigation on every page, including the library's own. The home page already has its
// own menu of buttons, so it is skipped.
document.addEventListener('DOMContentLoaded',function(){
var p=location.pathname;if(p=='/')return;
var n=document.createElement('nav');n.className='pnav';
[['/wifi','Wi-Fi'],['/param','Setup'],['/info','Info']].forEach(function(l){
var a=document.createElement('a');a.href=l[0];a.textContent=l[1];
if(p==l[0])a.className='on';n.appendChild(a)});
document.body.insertBefore(n,document.body.firstChild)});
</script>)css";

/**
 * Layout the library's own pages get from its stylesheet (centred column, full-width buttons).
 * Pages we serve ourselves load this first and then kPortalHeadHtml for the colours.
 */
constexpr char kStandalonePageBaseHtml[] =
    "<style>div,input,button{box-sizing:border-box}"
    ".wrap{display:inline-block;min-width:260px;max-width:460px}"
    "button{width:100%;border:0;cursor:pointer;border-radius:.6rem;font-size:1.2rem;margin:12px 0}"
    "dd{margin:0 0 8px}</style>";

static_assert(sizeof(kPortalHeadHtml) <= 3072, "portal CSS over its 3 KB budget");

}  // namespace services::portal
