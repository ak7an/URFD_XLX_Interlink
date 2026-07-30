<?php

function dashboard_footer_styles()
{
    ?>
.dashboard-footer{
margin:30px 30px 0 30px;
padding:14px 0 18px 0;
border-top:1px solid #2d425c;
color:#a0a0a0;
font-size:85%;
text-align:center;
}
.dashboard-footer p{
margin:0 0 6px 0;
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
    <?php
}

function dashboard_footer()
{
    ?>
<footer class="dashboard-footer">
<p>Powered by URFD_XLX_Interlink &mdash; AK7AN</p>
<a href="https://github.com/ak7an/URFD_XLX_Interlink" target="_blank" rel="noopener noreferrer">Get your own URFD_XLX_Interlink system</a>
</footer>
    <?php
}
