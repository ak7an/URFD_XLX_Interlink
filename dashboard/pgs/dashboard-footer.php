<?php

function dashboard_footer_styles()
{
    ?>
.dashboard-footer{
margin:30px 30px 0 30px;
padding:24px 0 22px 0;
border-top:1px solid #2d425c;
color:#a0a0a0;
font-size:95%;
text-align:center;
}
.dashboard-footer p,
.dashboard-footer a{
line-height:1.45;
}
.dashboard-footer p{
margin:0 0 10px 0;
font-weight:bold;
color:#d8e0e8;
}
.dashboard-footer a{
color:#66ccff;
font-weight:bold;
text-decoration:none;
}
.dashboard-footer a:hover{
color:#66ccff;
text-decoration:underline;
}
.dashboard-footer .project-link{
color:#FFD700;
text-decoration:underline;
}
.dashboard-footer .project-link:hover{
color:#FFE866;
}
.dashboard-footer .system-link{
display:inline-flex;
align-items:center;
justify-content:center;
gap:6px;
font-size:1.08em;
}
.dashboard-footer .external-link-icon{
width:14px;
height:14px;
flex:0 0 auto;
fill:none;
stroke:currentColor;
stroke-width:2;
stroke-linecap:round;
stroke-linejoin:round;
}
@media (max-width:480px){
.dashboard-footer{
margin-left:16px;
margin-right:16px;
font-size:92%;
}
.dashboard-footer .system-link{
font-size:1.02em;
}
}
    <?php
}

function dashboard_footer()
{
    ?>
<footer class="dashboard-footer">
<p>Powered by <a class="project-link" href="https://github.com/ak7an/URFD_XLX_Interlink" target="_blank" rel="noopener noreferrer">URFD_XLX_Interlink</a> &mdash; AK7AN</p>
<a class="system-link" href="https://github.com/ak7an/URFD_XLX_Interlink" target="_blank" rel="noopener noreferrer"><svg class="external-link-icon" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M14 3h7v7"></path><path d="M10 14L21 3"></path><path d="M21 14v6a1 1 0 0 1-1 1H4a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1h6"></path></svg><span>Get your own URFD_XLX_Interlink system</span></a>
</footer>
    <?php
}
