/* FVCOUNT.REX - counts the colours of pictures.
     RX FVCOUNT C:\PICS\A.PNG C:\PICS\B.IFF ...                        */
parse arg pics
options results
options failat 11
address 'FVIEW.1'
do while pics ~= ''
    parse var pics pic pics
    'OPEN' pic
    if rc > 0 then do; say pic': cannot open'; iterate; end
    'INFO'; parse var result w h type .
    'COUNT'; parse var result real seen used .
    say pic':' w'x'h type',' real 'colours,' seen 'on the screen'
    'CLOSE'
end
